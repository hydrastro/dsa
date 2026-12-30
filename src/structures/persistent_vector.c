#include "core/reset.h"
#include "core/retain.h"
#include <dsa/core/checked.h>
#include <dsa/structures/persistent_vector.h>
#include <string.h>

typedef ds_pvec_node_t pv_node_t;
typedef const ds_pvec_config_t pv_cfg_t;

#define PV_NONE ((size_t) - 1)

static size_t pv_header(void) {
  size_t h = sizeof(pv_node_t);
  (void)ds_size_align(h, DS_MAX_ALIGN, &h);
  return h;
}

static size_t pv_width(pv_cfg_t *cfg) { return (size_t)1 << cfg->bits; }

static pv_node_t **pv_children(pv_node_t *n) {
  return (pv_node_t **)(void *)((unsigned char *)n + pv_header());
}

static unsigned char *pv_elems(pv_node_t *n) {
  return (unsigned char *)n + pv_header();
}

static unsigned char *pv_elem(pv_cfg_t *cfg, pv_node_t *n, size_t i) {
  return pv_elems(n) + i * cfg->elem_size;
}

static size_t pv_tailoff(const ds_pvec_t *v) {
  size_t bits = v->config->bits;
  return v->size < pv_width(v->config) ? 0 : ((v->size - 1) >> bits) << bits;
}

static pv_node_t *pv_alloc(pv_cfg_t *cfg, bool leaf) {
  size_t payload = leaf ? pv_width(cfg) * cfg->elem_size
                        : pv_width(cfg) * sizeof(pv_node_t *);
  pv_node_t *n = (pv_node_t *)ds_context_alloc(
      cfg->context, pv_header() + (payload == 0 ? 1 : payload));
  if (n == NULL) {
    return NULL;
  }
  n->refs = 1;
  n->count = 0;
  if (!leaf) {
    DS_RESET_ARRAY(pv_node_t *, pv_children(n), pv_width(cfg));
  }
  return n;
}

static void pv_release(pv_cfg_t *cfg, pv_node_t *n, unsigned level) {
  size_t i;
  if (n == NULL || --n->refs > 0) {
    return;
  }
  if (level == 0) {
    if (cfg->destroy_elem != NULL) {
      for (i = 0; i < n->count; i++) {
        cfg->destroy_elem(pv_elem(cfg, n, i), cfg->user);
      }
    }
  } else {
    for (i = 0; i < pv_width(cfg); i++) {
      pv_release(cfg, pv_children(n)[i], level - cfg->bits);
    }
  }
  ds_context_free(cfg->context, n);
}

static bool pv_copy_elem(pv_cfg_t *cfg, void *dst, const void *src) {
  if (cfg->copy_elem != NULL) {
    return cfg->copy_elem(dst, src, cfg->user);
  }
  memcpy(dst, src, cfg->elem_size);
  return true;
}

static void pv_destroy_elem(pv_cfg_t *cfg, void *elem) {
  if (cfg->destroy_elem != NULL) {
    cfg->destroy_elem(elem, cfg->user);
  }
}

/* new full-width leaf with the first count elements of src (slot replace,
 * if < count, taking elem instead) and then extra (if not NULL) appended */
static pv_node_t *pv_copy_leaf(pv_cfg_t *cfg, pv_node_t *src, size_t count,
                               size_t replace, const void *elem,
                               const void *extra, ds_status_t *err) {
  pv_node_t *n = pv_alloc(cfg, true);
  size_t i;
  if (n == NULL) {
    return NULL;
  }
  for (i = 0; i < count; i++) {
    const void *from = i == replace ? elem : pv_elem(cfg, src, i);
    if (!pv_copy_elem(cfg, pv_elem(cfg, n, i), from)) {
      *err = DS_ERR_CALLBACK;
      pv_release(cfg, n, 0);
      return NULL;
    }
    n->count = i + 1;
  }
  if (extra != NULL) {
    if (!pv_copy_elem(cfg, pv_elem(cfg, n, count), extra)) {
      *err = DS_ERR_CALLBACK;
      pv_release(cfg, n, 0);
      return NULL;
    }
    n->count = count + 1;
  }
  return n;
}

/* Copy only surviving siblings. A replaced child never needs a temporary
 * reference, even if it is shared by the maximum number of versions. */
static pv_node_t *pv_copy_inner(pv_cfg_t *cfg, pv_node_t *src, unsigned level,
                                size_t count, size_t skip, ds_status_t *err) {
  pv_node_t *n = pv_alloc(cfg, false);
  size_t i;
  if (n == NULL) {
    return NULL;
  }
  for (i = 0; i < count; i++) {
    pv_node_t *kid = pv_children(src)[i];
    if (i != skip) {
      if (!ds_ref_retain(&kid->refs)) {
        *err = DS_ERR_OVERFLOW;
        pv_release(cfg, n, level);
        return NULL;
      }
      pv_children(n)[i] = kid;
    }
  }
  n->count = count;
  return n;
}

/* chain of single-child interior nodes from level down to leaf (one new
 * reference to leaf) */
static pv_node_t *pv_new_path(pv_cfg_t *cfg, unsigned level, pv_node_t *leaf,
                              ds_status_t *err) {
  pv_node_t *n, *c;
  if (level == 0) {
    if (!ds_ref_retain(&leaf->refs)) {
      *err = DS_ERR_OVERFLOW;
      return NULL;
    }
    return leaf;
  }
  c = pv_new_path(cfg, level - cfg->bits, leaf, err);
  if (c == NULL) {
    return NULL;
  }
  n = pv_alloc(cfg, false);
  if (n == NULL) {
    pv_release(cfg, c, level - cfg->bits);
    return NULL;
  }
  pv_children(n)[0] = c;
  n->count = 1;
  return n;
}

/*
 * Ownership contract shared by the recursive helpers: with owned set the
 * caller hands over its reference to node, which nobody else holds, and
 * the node may be edited (the result holds that reference); otherwise
 * node is left alone and the result is a fresh reference. NULL means
 * failure with nothing changed. Owned levels only edit after
 * the levels below succeeded, and every level below an unowned one is
 * unowned, so a failure never leaves a partial edit.
 */
static pv_node_t *pv_push_tail(pv_cfg_t *cfg, pv_node_t *node, unsigned level,
                               bool owned, size_t idx, pv_node_t *leaf,
                               ds_status_t *err) {
  size_t sub = (idx >> level) & (pv_width(cfg) - 1);
  pv_node_t *child = pv_children(node)[sub], *nc, *ret;
  bool child_owned = false;
  if (level == cfg->bits) {
    nc = pv_new_path(cfg, 0, leaf, err);
  } else if (child != NULL) {
    child_owned = owned && child->refs == 1;
    nc = pv_push_tail(cfg, child, level - cfg->bits, child_owned, idx,
                      leaf, err);
  } else {
    nc = pv_new_path(cfg, level - cfg->bits, leaf, err);
  }
  if (nc == NULL) {
    return NULL;
  }
  if (owned) {
    ret = node;
    if (child != NULL && !child_owned) {
      pv_release(cfg, child, level - cfg->bits);
    }
  } else {
    ret = pv_copy_inner(cfg, node, level, node->count, sub, err);
    if (ret == NULL) {
      pv_release(cfg, nc, level - cfg->bits);
      return NULL;
    }
  }
  pv_children(ret)[sub] = nc;
  if (ret->count < sub + 1) {
    ret->count = sub + 1;
  }
  return ret;
}

/* drop the leaf holding element idx (the last leaf); *out may be NULL
 * when node empties. Returns false on failure. */
static bool pv_pop_tail(pv_cfg_t *cfg, pv_node_t *node, unsigned level,
                        bool owned, size_t idx, pv_node_t **out,
                        ds_status_t *err) {
  size_t sub = (idx >> level) & (pv_width(cfg) - 1);
  pv_node_t *child = pv_children(node)[sub], *nc = NULL, *ret;
  bool child_owned = false;
  if (level > cfg->bits) {
    child_owned = owned && child->refs == 1;
    if (!pv_pop_tail(cfg, child, level - cfg->bits, child_owned, idx,
                     &nc, err)) {
      return false;
    }
  }
  if (nc == NULL && sub == 0) {
    /* node empties */
    if (owned) {
      if (child_owned) {
        pv_children(node)[sub] = NULL; /* consumed below */
      }
      pv_release(cfg, node, level);
    }
    *out = NULL;
    return true;
  }
  if (owned) {
    ret = node;
    if (!child_owned) {
      pv_release(cfg, child, level - cfg->bits);
    }
  } else {
    ret = pv_copy_inner(cfg, node, level, node->count, sub, err);
    if (ret == NULL) {
      pv_release(cfg, nc, level - cfg->bits);
      return false;
    }
  }
  pv_children(ret)[sub] = nc;
  ret->count = nc != NULL ? sub + 1 : sub;
  *out = ret;
  return true;
}

static pv_node_t *pv_set_rec(pv_cfg_t *cfg, pv_node_t *node, unsigned level,
                             bool owned, size_t idx, const void *elem,
                             ds_status_t *err) {
  size_t sub = (idx >> level) & (pv_width(cfg) - 1);
  pv_node_t *child, *nc, *ret;
  bool child_owned;
  if (level == 0) {
    if (owned) {
      void *dst = pv_elem(cfg, node, sub);
      if (cfg->copy_elem != NULL) {
        void *tmp = ds_context_alloc(cfg->context,
                                     cfg->elem_size == 0 ? 1 : cfg->elem_size);
        if (tmp == NULL) {
          return NULL;
        }
        if (!cfg->copy_elem(tmp, elem, cfg->user)) {
          ds_context_free(cfg->context, tmp);
          *err = DS_ERR_CALLBACK;
          return NULL;
        }
        pv_destroy_elem(cfg, dst);
        memcpy(dst, tmp, cfg->elem_size);
        ds_context_free(cfg->context, tmp);
      } else {
        memmove(dst, elem, cfg->elem_size);
      }
      return node;
    }
    return pv_copy_leaf(cfg, node, node->count, sub, elem, NULL, err);
  }
  child = pv_children(node)[sub];
  child_owned = owned && child->refs == 1;
  nc = pv_set_rec(cfg, child, level - cfg->bits, child_owned, idx, elem,
                  err);
  if (nc == NULL) {
    return NULL;
  }
  if (owned) {
    if (!child_owned) {
      pv_release(cfg, child, level - cfg->bits);
    }
    pv_children(node)[sub] = nc;
    return node;
  }
  ret = pv_copy_inner(cfg, node, level, node->count, sub, err);
  if (ret == NULL) {
    pv_release(cfg, nc, level - cfg->bits);
    return NULL;
  }
  pv_children(ret)[sub] = nc;
  return ret;
}

static pv_node_t *pv_leaf_for(const ds_pvec_t *v, size_t i) {
  pv_cfg_t *cfg = v->config;
  pv_node_t *n = v->root;
  unsigned level;
  for (level = v->shift; level > 0; level -= cfg->bits) {
    n = pv_children(n)[(i >> level) & (pv_width(cfg) - 1)];
  }
  return n;
}

/* ---- public ---- */

void ds_pvec_config_init(ds_pvec_config_t *config, size_t elem_size) {
  if (config == NULL) {
    return;
  }
  DS_RESET_OBJECT(ds_pvec_config_t, *config);
  config->elem_size = elem_size;
  config->bits = 5;
}

ds_status_t ds_pvec_config_from_schema(ds_pvec_config_t *config,
                                       const ds_schema_t *schema) {
  ds_status_t st;
  if (config == NULL || schema == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_schema_validate(schema);
  if (st != DS_OK) {
    return st;
  }
  ds_pvec_config_init(config, schema->size);
  config->copy_elem = schema->copy;
  config->destroy_elem = schema->destroy;
  config->user = schema->user;
  return DS_OK;
}

ds_status_t ds_pvec_init(ds_pvec_t *vec, const ds_pvec_config_t *config) {
  size_t bytes;
  if (vec == NULL || config == NULL) {
    return DS_ERR_NULL;
  }
  if (config->bits == 0 || config->bits > 8) {
    return DS_ERR_INVALID;
  }
  /* versions share leaves by copying them: an element that owns a
   * resource (destroy_elem) must be duplicable, or two leaves would both
   * destroy it */
  if (config->destroy_elem != NULL && config->copy_elem == NULL) {
    return DS_ERR_INVALID;
  }
  if (!ds_size_mul_add(pv_width(config), sizeof(pv_node_t *), pv_header(),
                       &bytes) ||
      !ds_size_mul(pv_width(config), config->elem_size, &bytes) ||
      !ds_size_add(bytes, pv_header(), &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  vec->root = NULL;
  vec->tail = NULL;
  vec->size = 0;
  vec->shift = config->bits;
  vec->config = config;
  return DS_OK;
}

ds_status_t ds_pvec_copy(const ds_pvec_t *vec, ds_pvec_t *out) {
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (vec == out) {
    return DS_OK;
  }
  if (vec->root != NULL && !ds_ref_retain(&vec->root->refs)) {
    return DS_ERR_OVERFLOW;
  }
  if (vec->tail != NULL && !ds_ref_retain(&vec->tail->refs)) {
    pv_release(vec->config, vec->root, vec->shift);
    return DS_ERR_OVERFLOW;
  }
  *out = *vec;
  return DS_OK;
}

void ds_pvec_release(ds_pvec_t *vec) {
  if (vec == NULL || vec->config == NULL) {
    return;
  }
  pv_release(vec->config, vec->root, vec->shift);
  pv_release(vec->config, vec->tail, 0);
  vec->root = NULL;
  vec->tail = NULL;
  vec->size = 0;
  vec->shift = vec->config->bits;
}

size_t ds_pvec_size(const ds_pvec_t *vec) {
  return vec == NULL ? 0 : vec->size;
}

const void *ds_pvec_get(const ds_pvec_t *vec, size_t index) {
  size_t off;
  if (vec == NULL || index >= vec->size) {
    return NULL;
  }
  off = pv_tailoff(vec);
  if (index >= off) {
    return pv_elem(vec->config, vec->tail, index - off);
  }
  return pv_elem(vec->config, pv_leaf_for(vec, index),
                 index & (pv_width(vec->config) - 1));
}

ds_status_t ds_pvec_push_back(const ds_pvec_t *vec, const void *elem,
                              ds_pvec_t *out) {
  pv_cfg_t *cfg;
  ds_pvec_t r;
  size_t n, tc;
  bool owned;
  ds_status_t err = DS_ERR_ALLOC;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  cfg = vec->config;
  owned = out == vec;
  n = vec->size;
  if (n == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  tc = n - pv_tailoff(vec);
  r = *vec;
  if (n == 0 || tc < pv_width(cfg)) {
    /* room in the tail */
    if (owned && vec->tail != NULL && vec->tail->refs == 1) {
      if (!pv_copy_elem(cfg, pv_elem(cfg, vec->tail, tc), elem)) {
        return DS_ERR_CALLBACK;
      }
      vec->tail->count = tc + 1;
      out->size = n + 1;
      return DS_OK;
    }
    r.tail = pv_copy_leaf(cfg, vec->tail, tc, PV_NONE, NULL, elem, &err);
    if (r.tail == NULL) {
      return err;
    }
    r.size = n + 1;
    if (owned) {
      pv_release(cfg, vec->tail, 0);
    } else if (r.root != NULL && !ds_ref_retain(&r.root->refs)) {
      pv_release(cfg, r.tail, 0);
      return DS_ERR_OVERFLOW;
    }
    *out = r;
    return DS_OK;
  }
  /* full tail: move it into the trie and start a new one */
  r.tail = pv_copy_leaf(cfg, NULL, 0, PV_NONE, NULL, elem, &err);
  if (r.tail == NULL) {
    return err;
  }
  if (vec->root == NULL) {
    r.root = pv_alloc(cfg, false);
    if (r.root == NULL) {
      pv_release(cfg, r.tail, 0);
      return DS_ERR_ALLOC;
    }
    if (!owned && !ds_ref_retain(&vec->tail->refs)) {
      pv_release(cfg, r.root, cfg->bits);
      pv_release(cfg, r.tail, 0);
      return DS_ERR_OVERFLOW;
    }
    pv_children(r.root)[0] = vec->tail;
    r.root->count = 1;
    r.shift = cfg->bits;
  } else if ((n >> cfg->bits) > ((size_t)1 << vec->shift)) {
    /* root overflow: grow a level */
    pv_node_t *path = pv_new_path(cfg, vec->shift, vec->tail, &err);
    if (path == NULL) {
      pv_release(cfg, r.tail, 0);
      return err;
    }
    r.root = pv_alloc(cfg, false);
    if (r.root == NULL) {
      pv_release(cfg, path, vec->shift);
      pv_release(cfg, r.tail, 0);
      return DS_ERR_ALLOC;
    }
    if (!owned && !ds_ref_retain(&vec->root->refs)) {
      pv_release(cfg, r.root, vec->shift + cfg->bits);
      pv_release(cfg, path, vec->shift);
      pv_release(cfg, r.tail, 0);
      return DS_ERR_OVERFLOW;
    }
    pv_children(r.root)[0] = vec->root;
    pv_children(r.root)[1] = path;
    r.root->count = 2;
    r.shift = vec->shift + cfg->bits;
    if (owned) {
      pv_release(cfg, vec->tail, 0);
    }
  } else {
    bool root_owned = owned && vec->root->refs == 1;
    r.root = pv_push_tail(cfg, vec->root, vec->shift, root_owned, n - 1,
                          vec->tail, &err);
    if (r.root == NULL) {
      pv_release(cfg, r.tail, 0);
      return err;
    }
    if (owned) {
      if (!root_owned) {
        pv_release(cfg, vec->root, vec->shift);
      }
      pv_release(cfg, vec->tail, 0);
    }
  }
  r.size = n + 1;
  *out = r;
  return DS_OK;
}

ds_status_t ds_pvec_pop_back(const ds_pvec_t *vec, void *out_elem,
                             ds_pvec_t *out) {
  pv_cfg_t *cfg;
  ds_pvec_t r;
  size_t n, tc;
  bool owned;
  ds_status_t err = DS_ERR_ALLOC;
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  cfg = vec->config;
  n = vec->size;
  if (n == 0) {
    return DS_EMPTY;
  }
  owned = out == vec;
  tc = n - pv_tailoff(vec);
  r = *vec;
  if (n == 1 || tc > 1) {
    bool edit = owned && tc > 1 && vec->tail->refs == 1;
    if (!edit) {
      r.tail = NULL;
      if (tc > 1) {
        r.tail = pv_copy_leaf(cfg, vec->tail, tc - 1, PV_NONE, NULL, NULL,
                              &err);
        if (r.tail == NULL) {
          return err;
        }
      }
      if (!owned && r.root != NULL && !ds_ref_retain(&r.root->refs)) {
        pv_release(cfg, r.tail, 0);
        return DS_ERR_OVERFLOW;
      }
    }
    if (out_elem != NULL &&
        !pv_copy_elem(cfg, out_elem, pv_elem(cfg, vec->tail, tc - 1))) {
      if (!edit) {
        pv_release(cfg, r.tail, 0);
        if (!owned) {
          pv_release(cfg, r.root, r.shift);
        }
      }
      return DS_ERR_CALLBACK;
    }
    if (edit) {
      pv_destroy_elem(cfg, pv_elem(cfg, vec->tail, tc - 1));
      vec->tail->count = tc - 1;
    } else if (owned) {
      pv_release(cfg, vec->tail, 0);
    }
    r.size = n - 1;
    *out = r;
    return DS_OK;
  }
  /* the tail empties: the trie's last leaf becomes the tail */
  {
    pv_node_t *leaf = pv_leaf_for(vec, n - 2), *nr;
    /* When an output clone can fail, stage all tree changes first. */
    bool root_owned = owned && vec->root->refs == 1 &&
                      (out_elem == NULL || cfg->copy_elem == NULL);
    if (!ds_ref_retain(&leaf->refs)) {
      return DS_ERR_OVERFLOW;
    }
    if (!pv_pop_tail(cfg, vec->root, vec->shift, root_owned, n - 2, &nr,
                     &err)) {
      pv_release(cfg, leaf, 0);
      return err;
    }
    if (out_elem != NULL &&
        !pv_copy_elem(cfg, out_elem, pv_elem(cfg, vec->tail, 0))) {
      pv_release(cfg, nr, vec->shift);
      pv_release(cfg, leaf, 0);
      return DS_ERR_CALLBACK;
    }
    r.shift = vec->shift;
    if (nr != NULL && r.shift > cfg->bits && nr->count == 1) {
      pv_node_t *c = pv_children(nr)[0];
      pv_children(nr)[0] = NULL; /* transfer from the unique new root */
      pv_release(cfg, nr, r.shift);
      nr = c;
      r.shift -= cfg->bits;
    }
    if (nr == NULL) {
      r.shift = cfg->bits;
    }
    r.root = nr;
    r.tail = leaf;
    r.size = n - 1;
    if (owned) {
      if (!root_owned) {
        pv_release(cfg, vec->root, vec->shift);
      }
      pv_release(cfg, vec->tail, 0);
    }
    *out = r;
    return DS_OK;
  }
}

ds_status_t ds_pvec_set(const ds_pvec_t *vec, size_t index, const void *elem,
                        ds_pvec_t *out) {
  pv_cfg_t *cfg;
  ds_pvec_t r;
  size_t off;
  bool owned;
  ds_status_t err = DS_ERR_ALLOC;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (index >= vec->size) {
    return DS_ERR_RANGE;
  }
  cfg = vec->config;
  owned = out == vec;
  off = pv_tailoff(vec);
  r = *vec;
  if (index >= off) {
    bool edit = owned && vec->tail->refs == 1;
    r.tail = pv_set_rec(cfg, vec->tail, 0, edit, index - off, elem, &err);
    if (r.tail == NULL) {
      return err;
    }
    if (owned && !edit) {
      pv_release(cfg, vec->tail, 0);
    } else if (!owned && r.root != NULL && !ds_ref_retain(&r.root->refs)) {
      pv_release(cfg, r.tail, 0);
      return DS_ERR_OVERFLOW;
    }
  } else {
    bool edit = owned && vec->root->refs == 1;
    r.root = pv_set_rec(cfg, vec->root, vec->shift, edit, index, elem, &err);
    if (r.root == NULL) {
      return err;
    }
    if (owned && !edit) {
      pv_release(cfg, vec->root, vec->shift);
    } else if (!owned && !ds_ref_retain(&r.tail->refs)) {
      pv_release(cfg, r.root, r.shift);
      return DS_ERR_OVERFLOW;
    }
  }
  *out = r;
  return DS_OK;
}

/* Keep complete leaves through last (an inclusive element index). Only
 * nodes on the right boundary of the prefix can need a new child list. */
static pv_node_t *pv_prefix(pv_cfg_t *cfg, pv_node_t *node, unsigned level,
                            size_t last, ds_status_t *err) {
  size_t slot = (last >> level) & (pv_width(cfg) - 1);
  bool partial = (last & (((size_t)1 << level) - 1)) !=
                 ((size_t)1 << level) - 1;
  pv_node_t *copy;
  if (!partial && slot + 1 == node->count) {
    if (!ds_ref_retain(&node->refs)) {
      *err = DS_ERR_OVERFLOW;
      return NULL;
    }
    return node;
  }
  copy = pv_copy_inner(cfg, node, level, slot + 1, partial ? slot : PV_NONE,
                       err);
  if (copy != NULL && partial) {
    pv_children(copy)[slot] = pv_prefix(cfg, pv_children(node)[slot],
                                        level - cfg->bits, last, err);
    if (pv_children(copy)[slot] == NULL) {
      pv_release(cfg, copy, level);
      return NULL;
    }
  }
  return copy;
}

ds_status_t ds_pvec_truncate(const ds_pvec_t *vec, size_t n, ds_pvec_t *out) {
  ds_pvec_t r;
  pv_cfg_t *cfg;
  ds_status_t err = DS_ERR_ALLOC;
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (n > vec->size) {
    return DS_ERR_RANGE;
  }
  if (n == vec->size) {
    return ds_pvec_copy(vec, out);
  }
  cfg = vec->config;
  r = *vec;
  r.size = n;
  r.root = r.tail = NULL;
  r.shift = cfg->bits;
  if (n != 0) {
    size_t off = pv_tailoff(&r);
    pv_node_t *leaf = off == pv_tailoff(vec) ? vec->tail
                                             : pv_leaf_for(vec, n - 1);
    if (n - off == leaf->count) {
      if (!ds_ref_retain(&leaf->refs)) {
        return DS_ERR_OVERFLOW;
      }
      r.tail = leaf;
    } else {
      r.tail = pv_copy_leaf(cfg, leaf, n - off, PV_NONE, NULL, NULL, &err);
      if (r.tail == NULL) {
        return err;
      }
    }
    if (off != 0) {
      pv_node_t *root = vec->root;
      r.shift = vec->shift;
      while (r.shift > cfg->bits && ((off - 1) >> r.shift) == 0) {
        root = pv_children(root)[0];
        r.shift -= cfg->bits;
      }
      r.root = pv_prefix(cfg, root, r.shift, off - 1, &err);
      if (r.root == NULL) {
        pv_release(cfg, r.tail, 0);
        return err;
      }
    }
  }
  if (vec == out) {
    ds_pvec_release(out);
  }
  *out = r;
  return DS_OK;
}

void ds_pvec_iter_init(ds_pvec_iter_t *it, const ds_pvec_t *vec,
                       size_t start) {
  if (it == NULL) {
    return;
  }
  it->vec = vec;
  it->index = start;
  it->leaf = NULL;
  it->leaf_base = 0;
}

const void *ds_pvec_iter_next(ds_pvec_iter_t *it) {
  const ds_pvec_t *v;
  size_t w;
  if (it == NULL || it->vec == NULL || it->index >= it->vec->size) {
    return NULL;
  }
  v = it->vec;
  w = pv_width(v->config);
  if (it->leaf == NULL || it->index < it->leaf_base ||
      it->index - it->leaf_base >= w) {
    size_t off = pv_tailoff(v);
    if (it->index >= off) {
      it->leaf = pv_elems(v->tail);
      it->leaf_base = off;
    } else {
      it->leaf = pv_elems(pv_leaf_for(v, it->index));
      it->leaf_base = it->index & ~(w - 1);
    }
  }
  return it->leaf + (it->index++ - it->leaf_base) * v->config->elem_size;
}

static ds_status_t pvec_step(ds_iter_t *it, bool reverse, ds_iter_item_t *item) {
  const ds_pvec_t *v = (const ds_pvec_t *)it->source;
  ds_pvec_iter_t *cache = (ds_pvec_iter_t *)it->user;
  (void)reverse;
  if (cache != NULL) {
    cache->index = item->index;
    item->value = ds_pvec_iter_next(cache);
  } else {
    item->value = ds_pvec_get(v, item->index);
  }
  item->value_size = v->config->elem_size;
  return item->value != NULL ? DS_OK : DS_ERR_STATE;
}

ds_status_t ds_pvec_as_iter(const ds_pvec_t *vec, ds_pvec_iter_t *cache,
                            ds_iter_t *it) {
  if (vec == NULL || it == NULL) {
    return DS_ERR_NULL;
  }
  if (vec->config == NULL) {
    return DS_ERR_STATE;
  }
  if (cache != NULL) {
    ds_pvec_iter_init(cache, vec, 0);
  }
  return ds_iter_init(it, vec, cache, pvec_step, NULL, DS_ITER_INDEXED,
                      vec->size);
}
