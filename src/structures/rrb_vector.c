#include "core/reset.h"
#include "core/retain.h"
#include <dsa/core/platform.h>
#include <dsa/core/checked.h>
#include <dsa/structures/rrb_vector.h>
#include <string.h>

#define RB_E 2 /* extra nodes a level may keep over the optimum */
#define RB_W DS_SIZE_BITS

typedef ds_rrb_node_t node_t;
typedef const ds_rrb_config_t cfg_t;

/* ---- layout ---- */

static size_t rb_m(cfg_t *c) { return (size_t)1 << c->bits; }

static size_t rb_hdr(void) {
  return (sizeof(node_t) + DS_MAX_ALIGN - 1) / DS_MAX_ALIGN * DS_MAX_ALIGN;
}

static size_t rb_sizes_off(cfg_t *c) {
  size_t off = rb_hdr() + rb_m(c) * sizeof(node_t *);
  return (off + DS_MAX_ALIGN - 1) / DS_MAX_ALIGN * DS_MAX_ALIGN;
}

static unsigned char *rb_elems(node_t *n) {
  return (unsigned char *)n + rb_hdr();
}

static const unsigned char *rb_celems(const node_t *n) {
  return (const unsigned char *)n + rb_hdr();
}

static node_t **rb_kids(node_t *n) {
  return (node_t **)(void *)((unsigned char *)n + rb_hdr());
}

static node_t *const *rb_ckids(const node_t *n) {
  return (node_t *const *)(const void *)((const unsigned char *)n + rb_hdr());
}

static size_t *rb_table(cfg_t *c, node_t *n) {
  return (size_t *)(void *)((unsigned char *)n + rb_sizes_off(c));
}

/* elements a subtree of height h can hold: M^(h + 1), saturating */
static size_t rb_cap(cfg_t *c, unsigned h) {
  size_t shift = (size_t)c->bits * ((size_t)h + 1);
  return shift >= RB_W ? (size_t)-1 : (size_t)1 << shift;
}

/* ---- nodes ---- */

static node_t *rb_alloc(cfg_t *c, bool leaf) {
  size_t bytes = leaf ? rb_hdr() + rb_m(c) * c->elem_size
                      : rb_sizes_off(c) + rb_m(c) * sizeof(size_t);
  node_t *n = (node_t *)ds_context_alloc(c->context, bytes);
  if (n != NULL) {
    n->refs = 1;
    n->count = 0;
    n->sizes = NULL;
  }
  return n;
}

static void rb_release_node(cfg_t *c, node_t *n, unsigned h) {
  size_t i;
  if (n == NULL || --n->refs > 0) {
    return;
  }
  if (h == 0) {
    if (c->destroy_elem != NULL) {
      for (i = 0; i < n->count; i++) {
        c->destroy_elem(rb_elems(n) + i * c->elem_size, c->user);
      }
    }
  } else {
    for (i = 0; i < n->count; i++) {
      rb_release_node(c, rb_kids(n)[i], h - 1);
    }
  }
  ds_context_free(c->context, n);
}

/* copy (clone) one element into uninitialised storage */
static bool rb_put(cfg_t *c, void *dst, const void *src) {
  if (c->copy_elem != NULL) {
    return c->copy_elem(dst, src, c->user);
  }
  memcpy(dst, src, c->elem_size);
  return true;
}

/* append k elements cloned from src to leaf n; on failure the clones made
 * so far stay in n (counted), so releasing n cleans up */
static bool rb_leaf_take(cfg_t *c, node_t *n, const unsigned char *src,
                         size_t k) {
  size_t i;
  for (i = 0; i < k; i++) {
    if (!rb_put(c, rb_elems(n) + n->count * c->elem_size,
                src + i * c->elem_size)) {
      return false;
    }
    n->count++;
  }
  return true;
}

/* The last table entry holds the total even for a balanced node.
 * Radix lookups still skip the table. Computing sizes while rebuilding a
 * path never needs to descend through the right edge of each sibling. */
static size_t rb_size(cfg_t *c, const node_t *n, unsigned h) {
  const size_t *table;
  if (h == 0) {
    return n->count;
  }
  table = (const size_t *)(const void *)((const unsigned char *)n +
                                         rb_sizes_off(c));
  return table[n->count - 1];
}

/* table and balance flag of an inner node at height h from its children */
static void rb_finish(cfg_t *c, node_t *n, unsigned h) {
  size_t *t = rb_table(c, n);
  size_t i;
  size_t acc = 0;
  bool balanced = true;
  for (i = 0; i < n->count; i++) {
    size_t s = rb_size(c, rb_kids(n)[i], h - 1);
    if (i + 1 < n->count && s != rb_cap(c, h - 1)) {
      balanced = false;
    }
    acc += s;
    t[i] = acc;
  }
  n->sizes = balanced ? NULL : t;
}

/* the child holding index *i of inner node n at height h; *i becomes the
 * index inside that child */
static size_t rb_slot(cfg_t *c, const node_t *n, unsigned h, size_t *i) {
  size_t shift = (size_t)c->bits * h;
  size_t slot = shift >= RB_W ? 0 : *i >> shift;
  if (n->sizes == NULL) {
    if (slot > 0) {
      *i -= slot << shift;
    }
    return slot;
  }
  if (slot >= n->count) {
    slot = n->count - 1;
  }
  while (n->sizes[slot] <= *i) {
    slot++;
  }
  if (slot > 0) {
    *i -= n->sizes[slot - 1];
  }
  return slot;
}

/* a path of single-child nodes of height h ending in a leaf holding elem */
static node_t *rb_chain(cfg_t *c, unsigned h, const void *elem,
                        ds_status_t *err) {
  node_t *n = rb_alloc(c, true);
  unsigned k;
  if (n == NULL) {
    return NULL;
  }
  if (!rb_leaf_take(c, n, (const unsigned char *)elem, 1)) {
    *err = DS_ERR_CALLBACK;
    rb_release_node(c, n, 0);
    return NULL;
  }
  for (k = 1; k <= h; k++) {
    node_t *p = rb_alloc(c, false);
    if (p == NULL) {
      rb_release_node(c, n, k - 1);
      return NULL;
    }
    rb_kids(p)[0] = n;
    p->count = 1;
    rb_finish(c, p, k);
    n = p;
  }
  return n;
}

/* Copy an interior node, skipping the child about to be replaced. */
static node_t *rb_inner_from(cfg_t *c, const node_t *src, size_t skip,
                             ds_status_t *err) {
  node_t *n = rb_alloc(c, false);
  size_t i;
  if (n == NULL) {
    return NULL;
  }
  for (i = 0; i < src->count; i++) {
    node_t *kid = rb_ckids(src)[i];
    if (i != skip && !ds_ref_retain(&kid->refs)) {
      while (i != 0) {
        i--;
        if (i != skip) {
          rb_kids(n)[i]->refs--;
        }
      }
      ds_context_free(c->context, n);
      *err = DS_ERR_OVERFLOW;
      return NULL;
    }
    rb_kids(n)[i] = kid;
  }
  n->count = src->count;
  return n;
}

/* ---- handles ---- */

static void rb_assign(ds_rrb_t *out, const ds_rrb_t *in_a,
                      const ds_rrb_t *in_b, node_t *root, unsigned height,
                      size_t size, cfg_t *c) {
  if (out == in_a || out == in_b) {
    ds_rrb_release(out);
  }
  out->root = root;
  out->height = height;
  out->size = size;
  out->config = c;
}

/* collapse single-child roots */
static ds_status_t rb_normalize(cfg_t *c, node_t **root, unsigned *height) {
  while (*root != NULL && *height > 0 && (*root)->count == 1) {
    node_t *kid = rb_kids(*root)[0];
    if ((*root)->refs == 1) {
      (*root)->count = 0; /* move the reference out */
    } else if (!ds_ref_retain(&kid->refs)) {
      rb_release_node(c, *root, *height);
      return DS_ERR_OVERFLOW;
    }
    rb_release_node(c, *root, *height);
    *root = kid;
    (*height)--;
  }
  return DS_OK;
}

void ds_rrb_config_init(ds_rrb_config_t *config, size_t elem_size) {
  if (config == NULL) {
    return;
  }
  DS_RESET_OBJECT(ds_rrb_config_t, *config);
  config->elem_size = elem_size;
  config->bits = 5;
}

ds_status_t ds_rrb_config_from_schema(ds_rrb_config_t *config,
                                      const ds_schema_t *schema) {
  ds_status_t st;
  if (config == NULL || schema == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_schema_validate(schema);
  if (st != DS_OK) {
    return st;
  }
  ds_rrb_config_init(config, schema->size);
  config->copy_elem = schema->copy;
  config->destroy_elem = schema->destroy;
  config->user = schema->user;
  return DS_OK;
}

ds_status_t ds_rrb_init(ds_rrb_t *vec, const ds_rrb_config_t *config) {
  size_t bytes;
  if (vec == NULL || config == NULL) {
    return DS_ERR_NULL;
  }
  if (config->bits < 2 || config->bits > 8 || config->elem_size == 0 ||
      (config->destroy_elem != NULL && config->copy_elem == NULL)) {
    return DS_ERR_INVALID;
  }
  if (!ds_size_mul(rb_m(config), config->elem_size, &bytes) ||
      !ds_size_add(bytes, rb_hdr(), &bytes) ||
      !ds_size_mul_add(rb_m(config), sizeof(node_t *), rb_hdr(), &bytes) ||
      !ds_size_align(bytes, DS_MAX_ALIGN, &bytes) ||
      !ds_size_mul_add(rb_m(config), sizeof(size_t), bytes, &bytes) ||
      !ds_size_mul(2 * rb_m(config), sizeof(node_t *), &bytes) ||
      !ds_size_mul(2 * rb_m(config), sizeof(size_t), &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  DS_RESET_OBJECT(ds_rrb_t, *vec);
  vec->config = config;
  return DS_OK;
}

/* Fill each subtree except the right edge to capacity. The height is
 * bounded by the value bits in size_t divided by the radix bits. */
static node_t *rb_build(cfg_t *c, unsigned h, const unsigned char *p,
                        size_t count, ds_status_t *err) {
  node_t *n = rb_alloc(c, h == 0);
  if (n == NULL) {
    *err = DS_ERR_ALLOC;
    return NULL;
  }
  if (h == 0) {
    if (c->copy_elem == NULL) {
      memcpy(rb_elems(n), p, count * c->elem_size);
      n->count = count;
    } else if (!rb_leaf_take(c, n, p, count)) {
      *err = DS_ERR_CALLBACK;
      rb_release_node(c, n, 0);
      return NULL;
    }
  } else {
    size_t capacity = rb_cap(c, h - 1);
    while (count != 0) {
      size_t k = count < capacity ? count : capacity;
      node_t *child = rb_build(c, h - 1, p, k, err);
      if (child == NULL) {
        rb_release_node(c, n, h);
        return NULL;
      }
      rb_kids(n)[n->count++] = child;
      count -= k;
      p += k * c->elem_size;
    }
    rb_finish(c, n, h);
  }
  return n;
}

ds_status_t ds_rrb_from_array(ds_rrb_t *out, const ds_rrb_config_t *config,
                              const void *items, size_t count) {
  ds_rrb_t v;
  ds_status_t st;
  if (out == NULL || (items == NULL && count != 0)) {
    return DS_ERR_NULL;
  }
  st = ds_rrb_init(&v, config);
  if (st != DS_OK) {
    return st;
  }
  if (count > (size_t)-1 / config->elem_size) {
    return DS_ERR_OVERFLOW;
  }
  if (count != 0) {
    while (rb_cap(config, v.height) < count) {
      v.height++;
    }
    v.root = rb_build(config, v.height, (const unsigned char *)items, count,
                      &st);
    if (v.root == NULL) {
      return st;
    }
    v.size = count;
  }
  *out = v;
  return DS_OK;
}

ds_status_t ds_rrb_copy(const ds_rrb_t *vec, ds_rrb_t *out) {
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (vec != out) {
    if (vec->root != NULL && !ds_ref_retain(&vec->root->refs)) {
      return DS_ERR_OVERFLOW;
    }
    *out = *vec;
  }
  return DS_OK;
}

void ds_rrb_release(ds_rrb_t *vec) {
  if (vec == NULL) {
    return;
  }
  if (vec->root != NULL && vec->config != NULL) {
    rb_release_node(vec->config, vec->root, vec->height);
  }
  vec->root = NULL;
  vec->size = 0;
  vec->height = 0;
}

size_t ds_rrb_size(const ds_rrb_t *vec) { return vec == NULL ? 0 : vec->size; }

const void *ds_rrb_get(const ds_rrb_t *vec, size_t index) {
  const node_t *n;
  unsigned h;
  if (vec == NULL || index >= vec->size) {
    return NULL;
  }
  n = vec->root;
  for (h = vec->height; h > 0; h--) {
    n = rb_ckids(n)[rb_slot(vec->config, n, h, &index)];
  }
  return rb_celems(n) + index * vec->config->elem_size;
}

/* ---- set ---- */

static node_t *rb_set(cfg_t *c, const node_t *n, unsigned h, size_t i,
                      const void *elem, ds_status_t *err) {
  node_t *m;
  if (h == 0) {
    m = rb_alloc(c, true);
    if (m == NULL) {
      return NULL;
    }
    if (!rb_leaf_take(c, m, rb_celems(n), i) ||
        !rb_leaf_take(c, m, (const unsigned char *)elem, 1) ||
        !rb_leaf_take(c, m, rb_celems(n) + (i + 1) * c->elem_size,
                      n->count - i - 1)) {
      rb_release_node(c, m, 0);
      *err = DS_ERR_CALLBACK;
      return NULL;
    }
    return m;
  } else {
    size_t slot = rb_slot(c, n, h, &i);
    node_t *kid = rb_set(c, rb_ckids(n)[slot], h - 1, i, elem, err);
    if (kid == NULL) {
      return NULL;
    }
    m = rb_inner_from(c, n, slot, err);
    if (m == NULL) {
      rb_release_node(c, kid, h - 1);
      return NULL;
    }
    rb_kids(m)[slot] = kid;
    m->sizes = n->sizes == NULL ? NULL : rb_table(c, m);
    if (m->sizes != NULL) {
      memcpy(m->sizes, n->sizes, n->count * sizeof(size_t));
    } else {
      rb_table(c, m)[n->count - 1] = rb_size(c, n, h);
    }
    return m;
  }
}

ds_status_t ds_rrb_set(const ds_rrb_t *vec, size_t index, const void *elem,
                       ds_rrb_t *out) {
  node_t *root;
  ds_status_t err = DS_ERR_ALLOC;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (index >= vec->size) {
    return DS_ERR_RANGE;
  }
  root = rb_set(vec->config, vec->root, vec->height, index, elem, &err);
  if (root == NULL) {
    return err;
  }
  rb_assign(out, vec, NULL, root, vec->height, vec->size, vec->config);
  return DS_OK;
}

/* ---- push_back / pop_back ---- */

/* *out: n with elem appended, or NULL when the subtree has no room */
static ds_status_t rb_push(cfg_t *c, const node_t *n, unsigned h,
                           const void *elem, node_t **out) {
  node_t *m;
  *out = NULL;
  if (h == 0) {
    if (n->count == rb_m(c)) {
      return DS_OK;
    }
    m = rb_alloc(c, true);
    if (m == NULL) {
      return DS_ERR_ALLOC;
    }
    if (!rb_leaf_take(c, m, rb_celems(n), n->count) ||
        !rb_leaf_take(c, m, (const unsigned char *)elem, 1)) {
      rb_release_node(c, m, 0);
      return DS_ERR_CALLBACK;
    }
    *out = m;
    return DS_OK;
  } else {
    node_t *kid;
    ds_status_t err = DS_ERR_ALLOC;
    ds_status_t st = rb_push(c, rb_ckids(n)[n->count - 1], h - 1, elem, &kid);
    if (st != DS_OK) {
      return st;
    }
    if (kid == NULL) {
      if (n->count == rb_m(c)) {
        return DS_OK;
      }
      kid = rb_chain(c, h - 1, elem, &err);
      if (kid == NULL) {
        return err;
      }
      m = rb_inner_from(c, n, n->count, &err);
      if (m == NULL) {
        rb_release_node(c, kid, h - 1);
        return err;
      }
      rb_kids(m)[m->count++] = kid;
    } else {
      m = rb_inner_from(c, n, n->count - 1, &err);
      if (m == NULL) {
        rb_release_node(c, kid, h - 1);
        return err;
      }
      rb_kids(m)[m->count - 1] = kid;
    }
    rb_finish(c, m, h);
    *out = m;
    return DS_OK;
  }
}

ds_status_t ds_rrb_push_back(const ds_rrb_t *vec, const void *elem,
                             ds_rrb_t *out) {
  cfg_t *c;
  node_t *root;
  unsigned height;
  ds_status_t st, err = DS_ERR_ALLOC;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (vec->size == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  c = vec->config;
  height = vec->height;
  if (vec->root == NULL) {
    root = rb_chain(c, 0, elem, &err);
    if (root == NULL) {
      return err;
    }
  } else {
    st = rb_push(c, vec->root, vec->height, elem, &root);
    if (st != DS_OK) {
      return st;
    }
    if (root == NULL) {
      /* a full tree: a new root over it and a fresh path */
      node_t *path = rb_chain(c, vec->height, elem, &err);
      if (path == NULL) {
        return err;
      }
      root = rb_alloc(c, false);
      if (root == NULL) {
        rb_release_node(c, path, vec->height);
        return DS_ERR_ALLOC;
      }
      if (!ds_ref_retain(&vec->root->refs)) {
        rb_release_node(c, path, vec->height);
        rb_release_node(c, root, vec->height + 1);
        return DS_ERR_OVERFLOW;
      }
      rb_kids(root)[0] = vec->root;
      rb_kids(root)[1] = path;
      root->count = 2;
      height = vec->height + 1;
      rb_finish(c, root, height);
    }
  }
  rb_assign(out, vec, NULL, root, height, vec->size + 1, c);
  return DS_OK;
}

/* n without its last element; *out NULL when nothing is left */
static ds_status_t rb_pop(cfg_t *c, const node_t *n, unsigned h,
                          node_t **out) {
  node_t *m;
  *out = NULL;
  if (h == 0) {
    if (n->count == 1) {
      return DS_OK;
    }
    m = rb_alloc(c, true);
    if (m == NULL) {
      return DS_ERR_ALLOC;
    }
    if (!rb_leaf_take(c, m, rb_celems(n), n->count - 1)) {
      rb_release_node(c, m, 0);
      return DS_ERR_CALLBACK;
    }
    *out = m;
    return DS_OK;
  } else {
    node_t *kid;
    ds_status_t err = DS_ERR_ALLOC;
    ds_status_t st = rb_pop(c, rb_ckids(n)[n->count - 1], h - 1, &kid);
    if (st != DS_OK) {
      return st;
    }
    if (kid == NULL && n->count == 1) {
      return DS_OK;
    }
    m = rb_inner_from(c, n, n->count - 1, &err);
    if (m == NULL) {
      rb_release_node(c, kid, h - 1);
      return err;
    }
    if (kid == NULL) {
      m->count--;
    } else {
      rb_kids(m)[m->count - 1] = kid;
    }
    rb_finish(c, m, h);
    *out = m;
    return DS_OK;
  }
}

ds_status_t ds_rrb_pop_back(const ds_rrb_t *vec, void *out_elem,
                            ds_rrb_t *out) {
  cfg_t *c;
  node_t *root;
  unsigned height;
  ds_status_t st;
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (vec->size == 0) {
    return DS_EMPTY;
  }
  c = vec->config;
  st = rb_pop(c, vec->root, vec->height, &root);
  if (st != DS_OK) {
    return st;
  }
  height = vec->height;
  st = rb_normalize(c, &root, &height);
  if (st != DS_OK) {
    return st;
  }
  if (out_elem != NULL &&
      !rb_put(c, out_elem, ds_rrb_get(vec, vec->size - 1))) {
    rb_release_node(c, root, height);
    return DS_ERR_CALLBACK;
  }
  rb_assign(out, vec, NULL, root, root == NULL ? 0 : height, vec->size - 1, c);
  return DS_OK;
}

/* ---- slicing ---- */

/* Nonempty [from, to). Retain complete subtrees. Recursion visits only
 * boundary paths and clones only elements that will survive the slice. */
static ds_status_t rb_slice(cfg_t *c, node_t *n, unsigned h, size_t from,
                            size_t to, node_t **out) {
  node_t *m;
  if (from == 0 && to == rb_size(c, n, h)) {
    if (!ds_ref_retain(&n->refs)) {
      return DS_ERR_OVERFLOW;
    }
    *out = n;
    return DS_OK;
  }
  m = rb_alloc(c, h == 0);
  if (m == NULL) {
    return DS_ERR_ALLOC;
  }
  if (h == 0) {
    if (!rb_leaf_take(c, m, rb_elems(n) + from * c->elem_size, to - from)) {
      rb_release_node(c, m, 0);
      return DS_ERR_CALLBACK;
    }
  } else {
    size_t i = rb_slot(c, n, h, &from);
    size_t end = to - 1;
    size_t last = rb_slot(c, n, h, &end);
    for (; i <= last; i++) {
      node_t *kid = rb_kids(n)[i];
      size_t stop = i == last ? end + 1 : rb_size(c, kid, h - 1);
      ds_status_t st = rb_slice(c, kid, h - 1, from, stop,
                                &rb_kids(m)[m->count]);
      if (st != DS_OK) {
        rb_release_node(c, m, h);
        return st;
      }
      m->count++;
      from = 0;
    }
    rb_finish(c, m, h);
  }
  *out = m;
  return DS_OK;
}

ds_status_t ds_rrb_slice(const ds_rrb_t *vec, size_t from, size_t to,
                         ds_rrb_t *out) {
  cfg_t *c;
  node_t *root, *n;
  unsigned height;
  size_t size;
  ds_status_t st;
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (from > to || to > vec->size) {
    return DS_ERR_RANGE;
  }
  if (from == 0 && to == vec->size) {
    return ds_rrb_copy(vec, out);
  }
  c = vec->config;
  if (from == to) {
    rb_assign(out, vec, NULL, NULL, 0, 0, c);
    return DS_OK;
  }
  size = to - from;
  n = vec->root;
  height = vec->height;
  /* Descend to the lowest common ancestor without building unary roots. */
  while (height > 0) {
    size_t start = from, end = to - 1;
    size_t first = rb_slot(c, n, height, &start);
    if (first != rb_slot(c, n, height, &end)) {
      break;
    }
    n = rb_kids(n)[first];
    height--;
    from = start;
    to = end + 1;
  }
  st = rb_slice(c, n, height, from, to, &root);
  if (st != DS_OK) {
    return st;
  }
  rb_assign(out, vec, NULL, root, height, size, c);
  return DS_OK;
}

/* ---- concatenation ---- */

/* the plan: new item counts for the nodes in all (in place), returning
 * their number; at most E more nodes than ceil(total / M) remain */
static size_t rb_plan(cfg_t *c, size_t *s, size_t n) {
  size_t m = rb_m(c);
  unsigned long total = 0; /* at most 2 * 256 * 256 slots */
  size_t opt;
  size_t i;
  for (i = 0; i < n; i++) {
    total += s[i];
  }
  opt = (size_t)((total + m - 1) / m);
  i = 0;
  while (n > opt + RB_E) {
    size_t r;
    size_t j;
    while (s[i] > m - RB_E / 2) {
      i++;
    }
    r = s[i];
    while (r > 0) {
      size_t merged = r + s[i + 1] < m ? r + s[i + 1] : m;
      s[i] = merged;
      r = r + s[i + 1] - merged;
      i++;
    }
    for (j = i; j + 1 < n; j++) {
      s[j] = s[j + 1];
    }
    i--;
    n--;
  }
  return n;
}

/* rebuild the nodes of height h in all[0 .. n) to the item counts of the
 * plan. Nodes the plan leaves alone are shared. */
static ds_status_t rb_redistribute(cfg_t *c, node_t **all,
                                   unsigned h, const size_t *plan,
                                   size_t planned, node_t **out) {
  ds_status_t err = DS_ERR_ALLOC;
  size_t oi = 0; /* the old node feeding the next items */
  size_t oo = 0; /* items of it already used */
  size_t p;
  for (p = 0; p < planned; p++) {
    node_t *m;
    if (oo == 0 && all[oi]->count == plan[p]) {
      if (!ds_ref_retain(&all[oi]->refs)) {
        err = DS_ERR_OVERFLOW;
        goto fail;
      }
      out[p] = all[oi];
      oi++;
      continue;
    }
    m = rb_alloc(c, h == 0);
    if (m == NULL) {
      goto fail;
    }
    while (m->count < plan[p]) {
      size_t k = all[oi]->count - oo;
      if (k > plan[p] - m->count) {
        k = plan[p] - m->count;
      }
      if (h == 0) {
        if (!rb_leaf_take(c, m, rb_elems(all[oi]) + oo * c->elem_size, k)) {
          rb_release_node(c, m, 0);
          err = DS_ERR_CALLBACK;
          goto fail;
        }
      } else {
        size_t i;
        for (i = 0; i < k; i++) {
          node_t *kid = rb_kids(all[oi])[oo + i];
          if (!ds_ref_retain(&kid->refs)) {
            rb_release_node(c, m, h);
            err = DS_ERR_OVERFLOW;
            goto fail;
          }
          rb_kids(m)[m->count++] = kid;
        }
      }
      oo += k;
      if (oo == all[oi]->count) {
        oi++;
        oo = 0;
      }
    }
    if (h > 0) {
      rb_finish(c, m, h);
    }
    out[p] = m;
  }
  return DS_OK;
fail:
  while (p-- > 0) {
    rb_release_node(c, out[p], h);
  }
  return err;
}

/* Each recursive level finishes before its parent starts packing. Share
 * these buffers across the whole join, including both boundary paths. */
typedef struct rb_work {
  node_t **all;
  node_t **fresh;
  size_t *plan;
} rb_work_t;

/* the concatenation of l (height hl) and r (height hr) as a node of
 * height H + 1, H = max(hl, hr), with one or two children */
static ds_status_t rb_cat(cfg_t *c, node_t *l, unsigned hl, node_t *r,
                          unsigned hr, rb_work_t *work, node_t **out) {
  size_t m = rb_m(c);
  unsigned top = hl > hr ? hl : hr;
  node_t *mid = NULL;
  node_t **all = work->all;
  node_t **fresh = work->fresh;
  size_t *plan = work->plan;
  size_t n = 0;
  size_t planned;
  size_t i;
  node_t *res = NULL;
  ds_status_t st = DS_OK;
  *out = NULL;
  if (top == 0) {
    res = rb_alloc(c, false);
    if (res == NULL) {
      return DS_ERR_ALLOC;
    }
    if (l->count + r->count <= m) {
      node_t *leaf = rb_alloc(c, true);
      if (leaf == NULL || !rb_leaf_take(c, leaf, rb_elems(l), l->count) ||
          !rb_leaf_take(c, leaf, rb_elems(r), r->count)) {
        st = leaf == NULL ? DS_ERR_ALLOC : DS_ERR_CALLBACK;
        rb_release_node(c, leaf, 0);
        rb_release_node(c, res, 1);
        return st;
      }
      rb_kids(res)[0] = leaf;
      res->count = 1;
    } else {
      if (!ds_ref_retain(&l->refs)) {
        rb_release_node(c, res, 1);
        return DS_ERR_OVERFLOW;
      }
      rb_kids(res)[0] = l;
      res->count = 1;
      if (!ds_ref_retain(&r->refs)) {
        rb_release_node(c, res, 1);
        return DS_ERR_OVERFLOW;
      }
      rb_kids(res)[1] = r;
      res->count = 2;
    }
    rb_finish(c, res, 1);
    *out = res;
    return DS_OK;
  }
  if (hl > hr) {
    st = rb_cat(c, rb_kids(l)[l->count - 1], hl - 1, r, hr, work, &mid);
  } else if (hl < hr) {
    st = rb_cat(c, l, hl, rb_kids(r)[0], hr - 1, work, &mid);
  } else {
    st = rb_cat(c, rb_kids(l)[l->count - 1], hl - 1, rb_kids(r)[0], hr - 1,
                work, &mid);
  }
  if (st != DS_OK) {
    return st;
  }
  /* the children of height top - 1: l's but its last, mid's, r's but its
   * first */
  if (hl == top) {
    for (i = 0; i + 1 < l->count; i++) {
      all[n++] = rb_kids(l)[i];
    }
  }
  for (i = 0; i < mid->count; i++) {
    all[n++] = rb_kids(mid)[i];
  }
  if (hr == top) {
    for (i = 1; i < r->count; i++) {
      all[n++] = rb_kids(r)[i];
    }
  }
  for (i = 0; i < n; i++) {
    plan[i] = all[i]->count;
  }
  planned = rb_plan(c, plan, n);
  st = rb_redistribute(c, all, top - 1, plan, planned, fresh);
  if (st != DS_OK) {
    goto done;
  }
  /* one or two nodes of height top under the result */
  res = rb_alloc(c, false);
  if (res == NULL) {
    st = DS_ERR_ALLOC;
    for (i = 0; i < planned; i++) {
      rb_release_node(c, fresh[i], top - 1);
    }
  } else {
    size_t k = 0;
    while (k < planned && st == DS_OK) {
      size_t take = planned - k > m ? m : planned - k;
      node_t *p = rb_alloc(c, false);
      if (p == NULL) {
        st = DS_ERR_ALLOC;
        break;
      }
      memcpy(rb_kids(p), fresh + k, take * sizeof(node_t *));
      p->count = take;
      rb_finish(c, p, top);
      rb_kids(res)[res->count++] = p;
      k += take;
    }
    if (st != DS_OK) {
      /* the fresh nodes not yet handed to a parent */
      while (k < planned) {
        rb_release_node(c, fresh[k++], top - 1);
      }
      rb_release_node(c, res, top + 1);
      res = NULL;
    } else {
      rb_finish(c, res, top + 1);
    }
  }
done:
  rb_release_node(c, mid, top);
  *out = res;
  return st;
}

ds_status_t ds_rrb_concat(const ds_rrb_t *a, const ds_rrb_t *b,
                          ds_rrb_t *out) {
  cfg_t *c;
  node_t *res;
  node_t *root;
  rb_work_t work = {0};
  unsigned height;
  ds_status_t st;
  if (a == NULL || b == NULL || out == NULL || a->config == NULL ||
      b->config == NULL) {
    return DS_ERR_NULL;
  }
  if (b->config != a->config) {
    return DS_ERR_INVALID;
  }
  c = a->config;
  if (b->size > (size_t)-1 - a->size) {
    return DS_ERR_OVERFLOW;
  }
  if (a->root == NULL || b->root == NULL) {
    const ds_rrb_t *keep = a->root == NULL ? b : a;
    if (out == keep) {
      return DS_OK;
    }
    if (keep->root != NULL && !ds_ref_retain(&keep->root->refs)) {
      return DS_ERR_OVERFLOW;
    }
    rb_assign(out, a, b, keep->root, keep->height, keep->size, c);
    return DS_OK;
  }
  if (a->height != 0 || b->height != 0) {
    /* At most M - 1 from each side and two from the middle. */
    size_t slots = 2 * rb_m(c);
    work.all = (node_t **)ds_context_alloc_array(c->context, slots,
                                                sizeof(*work.all));
    if (work.all == NULL) {
      return DS_ERR_ALLOC;
    }
    work.fresh = (node_t **)ds_context_alloc_array(c->context, slots,
                                                  sizeof(*work.fresh));
    if (work.fresh == NULL) {
      ds_context_free(c->context, work.all);
      return DS_ERR_ALLOC;
    }
    work.plan = (size_t *)ds_context_alloc_array(c->context, slots,
                                                sizeof(*work.plan));
    if (work.plan == NULL) {
      ds_context_free(c->context, work.fresh);
      ds_context_free(c->context, work.all);
      return DS_ERR_ALLOC;
    }
  }
  st = rb_cat(c, a->root, a->height, b->root, b->height, &work, &res);
  ds_context_free(c->context, work.plan);
  ds_context_free(c->context, work.fresh);
  ds_context_free(c->context, work.all);
  if (st != DS_OK) {
    return st;
  }
  height = (a->height > b->height ? a->height : b->height) + 1;
  root = res;
  st = rb_normalize(c, &root, &height);
  if (st != DS_OK) {
    return st;
  }
  rb_assign(out, a, b, root, height, a->size + b->size, c);
  return DS_OK;
}

/* ---- built from the above ---- */

static ds_status_t rb_single(const ds_rrb_t *vec, const void *elem,
                             ds_rrb_t *one) {
  ds_status_t err = DS_ERR_ALLOC;
  one->config = vec->config;
  one->size = 1;
  one->height = 0;
  one->root = rb_chain(vec->config, 0, elem, &err);
  return one->root == NULL ? err : DS_OK;
}

ds_status_t ds_rrb_push_front(const ds_rrb_t *vec, const void *elem,
                              ds_rrb_t *out) {
  ds_rrb_t one;
  ds_status_t st;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (vec->size == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  st = rb_single(vec, elem, &one);
  if (st == DS_OK) {
    st = ds_rrb_concat(&one, vec, out);
    ds_rrb_release(&one);
  }
  return st;
}

ds_status_t ds_rrb_split(const ds_rrb_t *vec, size_t at, ds_rrb_t *left,
                         ds_rrb_t *right) {
  ds_rrb_t l;
  ds_rrb_t r;
  ds_status_t st;
  if (vec == NULL || left == NULL || right == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (left == right) {
    return DS_ERR_INVALID;
  }
  if (at > vec->size) {
    return DS_ERR_RANGE;
  }
  DS_RESET_OBJECT(ds_rrb_t, l);
  DS_RESET_OBJECT(ds_rrb_t, r);
  st = ds_rrb_slice(vec, 0, at, &l);
  if (st == DS_OK) {
    st = ds_rrb_slice(vec, at, vec->size, &r);
    if (st != DS_OK) {
      ds_rrb_release(&l);
    }
  }
  if (st != DS_OK) {
    return st;
  }
  if (left == vec || right == vec) {
    ds_rrb_t *in = left == vec ? left : right;
    ds_rrb_release(in);
  }
  *left = l;
  *right = r;
  return DS_OK;
}

ds_status_t ds_rrb_insert(const ds_rrb_t *vec, size_t at, const void *elem,
                          ds_rrb_t *out) {
  ds_rrb_t l;
  ds_rrb_t r;
  ds_rrb_t lx;
  ds_status_t st;
  if (vec == NULL || elem == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (at > vec->size) {
    return DS_ERR_RANGE;
  }
  if (vec->size == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  if (at == vec->size) {
    return ds_rrb_push_back(vec, elem, out);
  }
  DS_RESET_OBJECT(ds_rrb_t, l);
  DS_RESET_OBJECT(ds_rrb_t, r);
  DS_RESET_OBJECT(ds_rrb_t, lx);
  st = ds_rrb_split(vec, at, &l, &r);
  if (st != DS_OK) {
    return st;
  }
  st = ds_rrb_push_back(&l, elem, &lx);
  if (st == DS_OK) {
    ds_rrb_t res;
    DS_RESET_OBJECT(ds_rrb_t, res);
    st = ds_rrb_concat(&lx, &r, &res);
    if (st == DS_OK) {
      rb_assign(out, vec, NULL, res.root, res.height, res.size, vec->config);
    }
    ds_rrb_release(&lx);
  }
  ds_rrb_release(&l);
  ds_rrb_release(&r);
  return st;
}

ds_status_t ds_rrb_remove(const ds_rrb_t *vec, size_t at, void *out_elem,
                          ds_rrb_t *out) {
  ds_rrb_t l;
  ds_rrb_t r;
  ds_rrb_t res;
  ds_status_t st;
  if (vec == NULL || out == NULL || vec->config == NULL) {
    return DS_ERR_NULL;
  }
  if (at >= vec->size) {
    return DS_ERR_RANGE;
  }
  DS_RESET_OBJECT(ds_rrb_t, l);
  DS_RESET_OBJECT(ds_rrb_t, r);
  DS_RESET_OBJECT(ds_rrb_t, res);
  st = ds_rrb_slice(vec, 0, at, &l);
  if (st == DS_OK) {
    st = ds_rrb_slice(vec, at + 1, vec->size, &r);
  }
  if (st == DS_OK) {
    st = ds_rrb_concat(&l, &r, &res);
  }
  if (st == DS_OK && out_elem != NULL &&
      !rb_put(vec->config, out_elem, ds_rrb_get(vec, at))) {
    ds_rrb_release(&res);
    st = DS_ERR_CALLBACK;
  }
  ds_rrb_release(&l);
  ds_rrb_release(&r);
  if (st == DS_OK) {
    rb_assign(out, vec, NULL, res.root, res.height, res.size, vec->config);
  }
  return st;
}

/* ---- iteration and checks ---- */

void ds_rrb_iter_init(ds_rrb_iter_t *it, const ds_rrb_t *vec, size_t start) {
  if (it == NULL) {
    return;
  }
  DS_RESET_OBJECT(ds_rrb_iter_t, *it);
  it->vec = vec;
  it->index = start;
}

const void *ds_rrb_iter_next(ds_rrb_iter_t *it) {
  const ds_rrb_t *v;
  const void *p;
  if (it == NULL || it->vec == NULL || it->index >= it->vec->size) {
    return NULL;
  }
  v = it->vec;
  if (it->leaf == NULL || it->index >= it->leaf_end ||
      it->index < it->leaf_base) {
    /* find the leaf: the descent gives the offset inside it */
    const node_t *n = v->root;
    size_t i = it->index;
    unsigned h;
    for (h = v->height; h > 0; h--) {
      n = rb_ckids(n)[rb_slot(v->config, n, h, &i)];
    }
    it->leaf = rb_celems(n);
    it->leaf_base = it->index - i;
    it->leaf_end = it->leaf_base + n->count;
  }
  p = it->leaf + (it->index - it->leaf_base) * v->config->elem_size;
  it->index++;
  return p;
}

static bool rb_check_node(cfg_t *c, node_t *n, unsigned h, size_t *size) {
  size_t i;
  size_t acc = 0;
  bool balanced = true;
  if (n == NULL || n->refs == 0 || n->count == 0 || n->count > rb_m(c)) {
    return false;
  }
  if (h == 0) {
    *size = n->count;
    return n->sizes == NULL;
  }
  for (i = 0; i < n->count; i++) {
    size_t s;
    if (!rb_check_node(c, rb_kids(n)[i], h - 1, &s)) {
      return false;
    }
    if (i + 1 < n->count && s != rb_cap(c, h - 1)) {
      balanced = false;
    }
    acc += s;
    if (n->sizes != NULL && n->sizes[i] != acc) {
      return false;
    }
  }
  if (rb_size(c, n, h) != acc || balanced != (n->sizes == NULL)) {
    return false; /* a table exactly when radix indexing would fail */
  }
  *size = acc;
  return true;
}

bool ds_rrb_check(const ds_rrb_t *vec) {
  size_t s;
  if (vec == NULL || vec->config == NULL) {
    return false;
  }
  if (vec->root == NULL) {
    return vec->size == 0 && vec->height == 0;
  }
  return rb_check_node(vec->config, vec->root, vec->height, &s) &&
         s == vec->size && (vec->height == 0 || vec->root->count > 1);
}

static ds_status_t rrb_step(ds_iter_t *it, bool reverse, ds_iter_item_t *item) {
  const ds_rrb_t *v = (const ds_rrb_t *)it->source;
  ds_rrb_iter_t *cache = (ds_rrb_iter_t *)it->user;
  (void)reverse;
  if (cache != NULL) {
    cache->index = item->index;
    item->value = ds_rrb_iter_next(cache);
  } else {
    item->value = ds_rrb_get(v, item->index);
  }
  item->value_size = v->config->elem_size;
  return item->value != NULL ? DS_OK : DS_ERR_STATE;
}

ds_status_t ds_rrb_as_iter(const ds_rrb_t *vec, ds_rrb_iter_t *cache,
                            ds_iter_t *it) {
  if (vec == NULL || it == NULL) {
    return DS_ERR_NULL;
  }
  if (vec->config == NULL) {
    return DS_ERR_STATE;
  }
  if (cache != NULL) {
    ds_rrb_iter_init(cache, vec, 0);
  }
  return ds_iter_init(it, vec, cache, rrb_step, NULL, DS_ITER_INDEXED,
                      vec->size);
}
