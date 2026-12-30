#include "core/retain.h"
#include <dsa/core/checked.h>
#include <dsa/structures/finger_tree.h>
#include <string.h>

/*
 * Items are the elements (kind 0) and the 2-3 nodes built from them
 * (kind 2 or 3); a tree is empty (NULL), a single item, or deep: a
 * prefix and a suffix digit of 1-4 items around a middle tree of nodes.
 * Constructors retain their children. Views and splits borrow the selected
 * item from the original tree until the new roots are ready. Builders
 * release partially constructed paths on failure. Cached lengths bound
 * the depth even when repeatedly concatenating a tree with itself.
 */

typedef const ds_ftree_config_t cfg_t;

typedef struct fi {
  size_t refs;
  size_t size;
  int kind;
  struct fi *c[3];
} fi_t;

typedef struct ds_ftree_tree {
  size_t refs;
  size_t size;
  int deep;
  fi_t *pr[4];
  fi_t *sf[4];
  size_t npr;
  size_t nsf;
  struct ds_ftree_tree *mid;
} ft_t;

typedef struct ft_build {
  cfg_t *cfg;
  ds_status_t error;
} ft_build_t;

static bool ft_retain(ft_build_t *work, size_t *refs) {
  if (!ds_ref_retain(refs)) {
    work->error = DS_ERR_OVERFLOW;
    return false;
  }
  return true;
}

static size_t ft_align(size_t x) {
  size_t r = x;
  (void)ds_size_align(x, DS_MAX_ALIGN, &r);
  return r;
}

static size_t fi_moff(void) { return ft_align(sizeof(fi_t)); }

static size_t fi_eoff(cfg_t *c) {
  return ft_align(fi_moff() + c->measure_size);
}

static size_t ft_moff(void) { return ft_align(sizeof(ft_t)); }

static unsigned char *fi_m(fi_t *x) { return (unsigned char *)x + fi_moff(); }

static unsigned char *fi_e(cfg_t *c, fi_t *x) {
  return (unsigned char *)x + fi_eoff(c);
}

static const void *ft_m(cfg_t *c, ft_t *t) {
  return t == NULL ? c->identity
                   : (const void *)((unsigned char *)t + ft_moff());
}

static unsigned char *ft_mw(ft_t *t) { return (unsigned char *)t + ft_moff(); }

static void fi_release(cfg_t *c, fi_t *x) {
  int i;
  if (x == NULL || --x->refs > 0) {
    return;
  }
  if (x->kind == 0) {
    if (c->destroy_elem != NULL) {
      c->destroy_elem(fi_e(c, x), c->user);
    }
  } else {
    for (i = 0; i < x->kind; i++) {
      fi_release(c, x->c[i]);
    }
  }
  ds_context_free(c->context, x);
}

static void ft_release(cfg_t *c, ft_t *t) {
  size_t i;
  if (t == NULL || --t->refs > 0) {
    return;
  }
  for (i = 0; i < t->npr; i++) {
    fi_release(c, t->pr[i]);
  }
  for (i = 0; i < t->nsf; i++) {
    fi_release(c, t->sf[i]);
  }
  ft_release(c, t->mid);
  ds_context_free(c->context, t);
}

static fi_t *fi_elem(ft_build_t *work, const void *elem, bool take) {
  cfg_t *c = work->cfg;
  fi_t *x = (fi_t *)ds_context_alloc(c->context, fi_eoff(c) + c->elem_size);
  if (x == NULL) {
    return NULL;
  }
  x->refs = 1;
  x->size = 1;
  x->kind = 0;
  x->c[0] = x->c[1] = x->c[2] = NULL;
  if (!take && c->copy_elem != NULL) {
    if (!c->copy_elem(fi_e(c, x), elem, c->user)) {
      work->error = DS_ERR_CALLBACK;
      ds_context_free(c->context, x);
      return NULL;
    }
  } else {
    memcpy(fi_e(c, x), elem, c->elem_size);
  }
  c->measure(fi_m(x), fi_e(c, x), c->user);
  return x;
}

static fi_t *fi_node(ft_build_t *work, fi_t *a, fi_t *b, fi_t *d) {
  cfg_t *c = work->cfg;
  fi_t *x = (fi_t *)ds_context_alloc(c->context, fi_eoff(c));
  if (x == NULL) {
    return NULL;
  }
  x->refs = 1;
  x->size = a->size + b->size + (d != NULL ? d->size : 0);
  x->kind = 0;
  x->c[0] = a;
  x->c[1] = b;
  x->c[2] = d;
  while (x->kind < (d != NULL ? 3 : 2)) {
    if (!ft_retain(work, &x->c[x->kind]->refs)) {
      while (x->kind != 0) {
        x->c[--x->kind]->refs--;
      }
      ds_context_free(c->context, x);
      return NULL;
    }
    x->kind++;
  }
  memcpy(fi_m(x), fi_m(a), c->measure_size);
  c->combine(fi_m(x), fi_m(x), fi_m(b), c->user);
  if (d != NULL) {
    c->combine(fi_m(x), fi_m(x), fi_m(d), c->user);
  }
  return x;
}

/* deep tree (npr, nsf in 1..4) or, with nsf == 0, a single item */
static ft_t *ft_make(ft_build_t *work, fi_t *const *pr, size_t npr, ft_t *mid,
                     fi_t *const *sf, size_t nsf) {
  cfg_t *c = work->cfg;
  ft_t *t = (ft_t *)ds_context_alloc(c->context, ft_moff() + c->measure_size);
  size_t i;
  if (t == NULL) {
    return NULL;
  }
  t->refs = 1;
  t->deep = nsf > 0;
  t->npr = t->nsf = 0;
  if (mid != NULL && !ft_retain(work, &mid->refs)) {
    ds_context_free(c->context, t);
    return NULL;
  }
  t->mid = mid;
  t->size = mid != NULL ? mid->size : 0;
  memcpy(ft_mw(t), c->identity, c->measure_size);
  for (i = 0; i < npr; i++) {
    if (!ft_retain(work, &pr[i]->refs)) {
      ft_release(c, t);
      return NULL;
    }
    t->pr[t->npr++] = pr[i];
    t->size += pr[i]->size;
    c->combine(ft_mw(t), ft_mw(t), fi_m(pr[i]), c->user);
  }
  if (mid != NULL) {
    c->combine(ft_mw(t), ft_mw(t), ft_m(c, mid), c->user);
  }
  for (i = 0; i < nsf; i++) {
    if (!ft_retain(work, &sf[i]->refs)) {
      ft_release(c, t);
      return NULL;
    }
    t->sf[t->nsf++] = sf[i];
    t->size += sf[i]->size;
    c->combine(ft_mw(t), ft_mw(t), fi_m(sf[i]), c->user);
  }
  return t;
}

/* tree of up to 5 items */
static bool ft_from_items(ft_build_t *work, fi_t *const *items, size_t n,
                          ft_t **out) {
  if (n == 0) {
    *out = NULL;
    return true;
  }
  *out = n == 1 ? ft_make(work, items, 1, NULL, NULL, 0)
                : ft_make(work, items, 1, NULL, items + 1, n - 1);
  return *out != NULL;
}

static bool ft_push_front(ft_build_t *work, ft_t *t, fi_t *x, ft_t **out) {
  cfg_t *c = work->cfg;
  fi_t *items[2];
  if (t == NULL) {
    *out = ft_make(work, &x, 1, NULL, NULL, 0);
  } else if (!t->deep) {
    *out = ft_make(work, &x, 1, NULL, t->pr, 1);
  } else if (t->npr < 4) {
    fi_t *pr[4];
    size_t i;
    pr[0] = x;
    for (i = 0; i < t->npr; i++) {
      pr[i + 1] = t->pr[i];
    }
    *out = ft_make(work, pr, t->npr + 1, t->mid, t->sf, t->nsf);
  } else {
    ft_t *m;
    fi_t *node = fi_node(work, t->pr[1], t->pr[2], t->pr[3]);
    if (node == NULL) {
      return false;
    }
    if (!ft_push_front(work, t->mid, node, &m)) {
      fi_release(c, node);
      return false;
    }
    fi_release(c, node);
    items[0] = x;
    items[1] = t->pr[0];
    *out = ft_make(work, items, 2, m, t->sf, t->nsf);
    ft_release(c, m);
  }
  return *out != NULL;
}

static bool ft_push_back(ft_build_t *work, ft_t *t, fi_t *x, ft_t **out) {
  cfg_t *c = work->cfg;
  fi_t *items[2];
  if (t == NULL) {
    *out = ft_make(work, &x, 1, NULL, NULL, 0);
  } else if (!t->deep) {
    *out = ft_make(work, t->pr, 1, NULL, &x, 1);
  } else if (t->nsf < 4) {
    fi_t *sf[4];
    size_t i;
    for (i = 0; i < t->nsf; i++) {
      sf[i] = t->sf[i];
    }
    sf[t->nsf] = x;
    *out = ft_make(work, t->pr, t->npr, t->mid, sf, t->nsf + 1);
  } else {
    ft_t *m;
    fi_t *node = fi_node(work, t->sf[0], t->sf[1], t->sf[2]);
    if (node == NULL) {
      return false;
    }
    if (!ft_push_back(work, t->mid, node, &m)) {
      fi_release(c, node);
      return false;
    }
    fi_release(c, node);
    items[0] = t->sf[3];
    items[1] = x;
    *out = ft_make(work, t->pr, t->npr, m, items, 2);
    ft_release(c, m);
  }
  return *out != NULL;
}

static bool ft_view_l(ft_build_t *work, ft_t *t, fi_t **head, ft_t **rest);
static bool ft_view_r(ft_build_t *work, ft_t *t, ft_t **rest, fi_t **last);

/* tree from a possibly empty prefix, a middle and a suffix */
static bool ft_deep_l(ft_build_t *work, fi_t *const *pr, size_t npr, ft_t *mid,
                      fi_t *const *sf, size_t nsf, ft_t **out) {
  cfg_t *c = work->cfg;
  fi_t *h;
  ft_t *m;
  if (npr > 0) {
    *out = ft_make(work, pr, npr, mid, sf, nsf);
    return *out != NULL;
  }
  if (mid == NULL) {
    return ft_from_items(work, sf, nsf, out);
  }
  if (!ft_view_l(work, mid, &h, &m)) {
    return false;
  }
  *out = ft_make(work, h->c, (size_t)h->kind, m, sf, nsf);
  ft_release(c, m);
  return *out != NULL;
}

static bool ft_deep_r(ft_build_t *work, fi_t *const *pr, size_t npr, ft_t *mid,
                      fi_t *const *sf, size_t nsf, ft_t **out) {
  cfg_t *c = work->cfg;
  fi_t *l;
  ft_t *m;
  if (nsf > 0) {
    *out = ft_make(work, pr, npr, mid, sf, nsf);
    return *out != NULL;
  }
  if (mid == NULL) {
    return ft_from_items(work, pr, npr, out);
  }
  if (!ft_view_r(work, mid, &m, &l)) {
    return false;
  }
  *out = ft_make(work, pr, npr, m, l->c, (size_t)l->kind);
  ft_release(c, m);
  return *out != NULL;
}

static bool ft_view_l(ft_build_t *work, ft_t *t, fi_t **head, ft_t **rest) {
  bool ok;
  if (!t->deep) {
    *rest = NULL;
    ok = true;
  } else {
    ok = ft_deep_l(work, t->pr + 1, t->npr - 1, t->mid, t->sf, t->nsf, rest);
  }
  if (ok) {
    *head = t->pr[0];
  }
  return ok;
}

static bool ft_view_r(ft_build_t *work, ft_t *t, ft_t **rest, fi_t **last) {
  bool ok;
  if (!t->deep) {
    *rest = NULL;
    *last = t->pr[0];
    return true;
  }
  ok = ft_deep_r(work, t->pr, t->npr, t->mid, t->sf, t->nsf - 1, rest);
  if (ok) {
    *last = t->sf[t->nsf - 1];
  }
  return ok;
}

/* group 2..12 items into 2-3 nodes (fresh references in out) */
static bool ft_nodes(ft_build_t *work, fi_t *const *items, size_t n, fi_t **out,
                     size_t *k) {
  cfg_t *c = work->cfg;
  size_t i = 0, j;
  *k = 0;
  while (n - i > 0) {
    size_t left = n - i, take = left == 2 || left == 4 ? 2 : 3;
    out[*k] =
        fi_node(work, items[i], items[i + 1], take == 3 ? items[i + 2] : NULL);
    if (out[*k] == NULL) {
      for (j = 0; j < *k; j++) {
        fi_release(c, out[j]);
      }
      return false;
    }
    (*k)++;
    i += take;
  }
  return true;
}

static bool ft_app3(ft_build_t *work, ft_t *a, fi_t *const *ts, size_t nts,
                    ft_t *b, ft_t **out) {
  cfg_t *c = work->cfg;
  size_t i;
  if (a == NULL || b == NULL) {
    ft_t *acc = a != NULL ? a : b, *next;
    if (acc != NULL && !ft_retain(work, &acc->refs)) {
      return false;
    }
    for (i = 0; i < nts; i++) {
      bool ok = a == NULL ? ft_push_front(work, acc, ts[nts - 1 - i], &next)
                          : ft_push_back(work, acc, ts[i], &next);
      ft_release(c, acc);
      if (!ok) {
        return false;
      }
      acc = next;
    }
    *out = acc;
    return true;
  }
  if (!a->deep) {
    ft_t *r;
    bool ok;
    if (!ft_app3(work, NULL, ts, nts, b, &r)) {
      return false;
    }
    ok = ft_push_front(work, r, a->pr[0], out);
    ft_release(c, r);
    return ok;
  }
  if (!b->deep) {
    ft_t *r;
    bool ok;
    if (!ft_app3(work, a, ts, nts, NULL, &r)) {
      return false;
    }
    ok = ft_push_back(work, r, b->pr[0], out);
    ft_release(c, r);
    return ok;
  }
  {
    fi_t *list[12], *ns[4] = {NULL, NULL, NULL, NULL};
    size_t n = 0, k;
    ft_t *m;
    bool ok;
    for (i = 0; i < a->nsf; i++) {
      list[n++] = a->sf[i];
    }
    for (i = 0; i < nts; i++) {
      list[n++] = ts[i];
    }
    for (i = 0; i < b->npr; i++) {
      list[n++] = b->pr[i];
    }
    if (!ft_nodes(work, list, n, ns, &k)) {
      return false;
    }
    ok = ft_app3(work, a->mid, ns, k, b->mid, &m);
    for (i = 0; i < k; i++) {
      fi_release(c, ns[i]);
    }
    if (!ok) {
      return false;
    }
    *out = ft_make(work, a->pr, a->npr, m, b->sf, b->nsf);
    ft_release(c, m);
    return *out != NULL;
  }
}

/* ---- split and lookup ---- */

/* The accumulator always describes the prefix strictly before the
 * selected item. Descent and unwinding use the same two measures. */
typedef struct ft_split_ctx {
  ft_build_t work;
  ds_ftree_pred_t pred;
  void *user;
  unsigned char *acc;
  unsigned char *tmp;
} ft_split_ctx_t;

static bool ft_accept(ft_split_ctx_t *s, const void *measure) {
  cfg_t *c = s->work.cfg;
  c->combine(s->tmp, s->acc, measure, c->user);
  if (s->pred(s->tmp, s->user)) {
    return true;
  }
  memcpy(s->acc, s->tmp, c->measure_size);
  return false;
}

static size_t ft_scan(ft_split_ctx_t *s, fi_t *const *items, size_t n) {
  size_t k;
  for (k = 0; k < n; k++) {
    if (ft_accept(s, fi_m(items[k]))) {
      break;
    }
  }
  return k;
}

/* Given a matching group, its last item must match if no earlier one did. */
static size_t ft_choose(ft_split_ctx_t *s, fi_t *const *items, size_t n) {
  return ft_scan(s, items, n - 1);
}

static bool ft_split_tree(ft_split_ctx_t *s, ft_t *t, ft_t **l, fi_t **x,
                          ft_t **r) {
  ft_build_t *work = &s->work;
  cfg_t *c = work->cfg;
  size_t k;
  if (!t->deep) {
    *l = NULL;
    *r = NULL;
    *x = t->pr[0];
    return true;
  }
  k = ft_scan(s, t->pr, t->npr);
  if (k < t->npr) {
    if (!ft_from_items(work, t->pr, k, l)) {
      return false;
    }
    if (!ft_deep_l(work, t->pr + k + 1, t->npr - k - 1, t->mid,
                   t->sf, t->nsf, r)) {
      ft_release(c, *l);
      return false;
    }
    *x = t->pr[k];
    return true;
  }
  if (t->mid != NULL && ft_accept(s, ft_m(c, t->mid))) {
    ft_t *ml, *mr;
    fi_t *xs;
    bool ok;
    if (!ft_split_tree(s, t->mid, &ml, &xs, &mr)) {
      return false;
    }
    k = ft_choose(s, xs->c, (size_t)xs->kind);
    ok = ft_deep_r(work, t->pr, t->npr, ml, xs->c, k, l);
    if (ok) {
      ok = ft_deep_l(work, xs->c + k + 1, (size_t)xs->kind - k - 1, mr,
                     t->sf, t->nsf, r);
      if (!ok) {
        ft_release(c, *l);
      }
    }
    if (ok) {
      *x = xs->c[k];
    }
    ft_release(c, ml);
    ft_release(c, mr);
    return ok;
  }
  k = ft_choose(s, t->sf, t->nsf);
  if (!ft_deep_r(work, t->pr, t->npr, t->mid, t->sf, k, l)) {
    return false;
  }
  if (!ft_from_items(work, t->sf + k + 1, t->nsf - k - 1, r)) {
    ft_release(c, *l);
    return false;
  }
  *x = t->sf[k];
  return true;
}

static fi_t *ft_lookup_tree(ft_split_ctx_t *s, ft_t *t) {
  fi_t *x;
  for (;;) {
    size_t k;
    if (!t->deep) {
      x = t->pr[0];
      break;
    }
    k = ft_scan(s, t->pr, t->npr);
    if (k < t->npr) {
      x = t->pr[k];
      break;
    }
    if (t->mid == NULL || !ft_accept(s, ft_m(s->work.cfg, t->mid))) {
      x = t->sf[ft_choose(s, t->sf, t->nsf)];
      break;
    }
    t = t->mid;
  }
  while (x->kind != 0) {
    x = x->c[ft_choose(s, x->c, (size_t)x->kind)];
  }
  return x;
}

/* ---- public ---- */

ds_status_t ds_ftree_config_set_schema(ds_ftree_config_t *config,
                                       const ds_schema_t *schema) {
  ds_status_t st;
  if (config == NULL || schema == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_schema_validate(schema);
  if (st != DS_OK) {
    return st;
  }
  if (schema->user != NULL && config->user != NULL &&
      schema->user != config->user) {
    return DS_ERR_INVALID;
  }
  config->elem_size = schema->size;
  config->copy_elem = schema->copy;
  config->destroy_elem = schema->destroy;
  if (schema->user != NULL) {
    config->user = schema->user;
  }
  return DS_OK;
}

ds_status_t ds_ftree_init(ds_ftree_t *t, const ds_ftree_config_t *config) {
  size_t off, bytes;
  if (t == NULL || config == NULL || config->measure == NULL ||
      config->combine == NULL || config->identity == NULL) {
    return DS_ERR_NULL;
  }
  /* validate every size the helpers compute later, once: item header +
   * measure + padding + element, tree header + measure, split scratch */
  if (!ds_size_align(sizeof(fi_t), DS_MAX_ALIGN, &off) ||
      !ds_size_add(off, config->measure_size, &off) ||
      !ds_size_align(off, DS_MAX_ALIGN, &off) ||
      !ds_size_add(off, config->elem_size, &bytes) ||
      !ds_size_align(sizeof(ft_t), DS_MAX_ALIGN, &off) ||
      !ds_size_add(off, config->measure_size, &bytes) ||
      !ds_size_align(config->measure_size, DS_MAX_ALIGN, &off) ||
      !ds_size_add(off, config->measure_size, &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  t->root = NULL;
  t->config = config;
  return DS_OK;
}

ds_status_t ds_ftree_copy(const ds_ftree_t *t, ds_ftree_t *out) {
  if (t == NULL || out == NULL || t->config == NULL) {
    return DS_ERR_NULL;
  }
  if (t != out) {
    if (t->root != NULL && !ds_ref_retain(&t->root->refs)) {
      return DS_ERR_OVERFLOW;
    }
    *out = *t;
  }
  return DS_OK;
}

size_t ds_ftree_size(const ds_ftree_t *t) {
  return t == NULL || t->root == NULL ? 0 : t->root->size;
}

void ds_ftree_release(ds_ftree_t *t) {
  if (t == NULL || t->config == NULL) {
    return;
  }
  ft_release(t->config, t->root);
  t->root = NULL;
}

bool ds_ftree_is_empty(const ds_ftree_t *t) {
  return t == NULL || t->root == NULL;
}

void ds_ftree_measure(const ds_ftree_t *t, void *out) {
  if (t == NULL || out == NULL || t->config == NULL) {
    return;
  }
  memcpy(out, ft_m(t->config, t->root), t->config->measure_size);
}

const void *ds_ftree_front(const ds_ftree_t *t) {
  if (t == NULL || t->root == NULL) {
    return NULL;
  }
  return fi_e(t->config, t->root->pr[0]);
}

const void *ds_ftree_back(const ds_ftree_t *t) {
  ft_t *r;
  if (t == NULL || t->root == NULL) {
    return NULL;
  }
  r = t->root;
  return fi_e(t->config, r->deep ? r->sf[r->nsf - 1] : r->pr[0]);
}

/* install a new root into out (releasing out's old root when out is one
 * of the inputs) */
static void ft_install(ds_ftree_t *out, const ds_ftree_t *in, ft_t *root) {
  cfg_t *c = in->config;
  if (out == in) {
    ft_release(c, out->root);
  }
  out->root = root;
  out->config = c;
}

static ds_status_t ft_push(const ds_ftree_t *t, const void *elem,
                           ds_ftree_t *out, bool front, bool take) {
  ft_build_t work;
  cfg_t *c;
  fi_t *x;
  ft_t *r;
  bool ok;
  if (t == NULL || elem == NULL || out == NULL || t->config == NULL) {
    return DS_ERR_NULL;
  }
  if (ds_ftree_size(t) == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  c = t->config;
  if (!take && c->destroy_elem != NULL && c->copy_elem == NULL) {
    return DS_ERR_UNSUPPORTED;
  }
  work.cfg = c;
  work.error = DS_ERR_ALLOC;
  x = fi_elem(&work, elem, take);
  if (x == NULL) {
    return work.error;
  }
  ok = front ? ft_push_front(&work, t->root, x, &r)
             : ft_push_back(&work, t->root, x, &r);
  if (!ok && take) {
    ds_context_free(c->context, x); /* caller still owns the element */
  } else {
    fi_release(c, x);
  }
  if (!ok) {
    return work.error;
  }
  ft_install(out, t, r);
  return DS_OK;
}

ds_status_t ds_ftree_push_front(const ds_ftree_t *t, const void *elem,
                                ds_ftree_t *out) {
  return ft_push(t, elem, out, true, false);
}

ds_status_t ds_ftree_push_back(const ds_ftree_t *t, const void *elem,
                               ds_ftree_t *out) {
  return ft_push(t, elem, out, false, false);
}

ds_status_t ds_ftree_push_front_take(const ds_ftree_t *t, const void *elem,
                                     ds_ftree_t *out) {
  return ft_push(t, elem, out, true, true);
}

ds_status_t ds_ftree_push_back_take(const ds_ftree_t *t, const void *elem,
                                    ds_ftree_t *out) {
  return ft_push(t, elem, out, false, true);
}

static ds_status_t ft_pop(const ds_ftree_t *t, void *out_elem, ds_ftree_t *out,
                          bool front) {
  ft_build_t work;
  cfg_t *c;
  fi_t *x;
  ft_t *r;
  bool ok;
  if (t == NULL || out == NULL || t->config == NULL) {
    return DS_ERR_NULL;
  }
  if (t->root == NULL) {
    return DS_EMPTY;
  }
  c = t->config;
  if (out_elem != NULL && c->destroy_elem != NULL && c->copy_elem == NULL) {
    return DS_ERR_UNSUPPORTED; /* an owned element cannot be byte-copied */
  }
  work.cfg = c;
  work.error = DS_ERR_ALLOC;
  ok = front ? ft_view_l(&work, t->root, &x, &r)
             : ft_view_r(&work, t->root, &r, &x);
  if (!ok) {
    return work.error;
  }
  if (out_elem != NULL) {
    /* other versions may still hold the element: hand out a clone, or
     * plain bytes when nothing is owned */
    bool copied = true;
    if (c->copy_elem != NULL) {
      copied = c->copy_elem(out_elem, fi_e(c, x), c->user);
    } else {
      memcpy(out_elem, fi_e(c, x), c->elem_size);
    }
    if (!copied) {
      ft_release(c, r);
      return DS_ERR_CALLBACK;
    }
  }
  ft_install(out, t, r);
  return DS_OK;
}

ds_status_t ds_ftree_pop_front(const ds_ftree_t *t, void *out_elem,
                               ds_ftree_t *out) {
  return ft_pop(t, out_elem, out, true);
}

ds_status_t ds_ftree_pop_back(const ds_ftree_t *t, void *out_elem,
                              ds_ftree_t *out) {
  return ft_pop(t, out_elem, out, false);
}

ds_status_t ds_ftree_concat(const ds_ftree_t *a, const ds_ftree_t *b,
                            ds_ftree_t *out) {
  ft_build_t work;
  ft_t *r;
  if (a == NULL || b == NULL || out == NULL || a->config == NULL ||
      b->config == NULL) {
    return DS_ERR_NULL;
  }
  if (a->config != b->config) {
    return DS_ERR_INVALID;
  }
  if (ds_ftree_size(b) > (size_t)-1 - ds_ftree_size(a)) {
    return DS_ERR_OVERFLOW;
  }
  work.cfg = a->config;
  work.error = DS_ERR_ALLOC;
  if (!ft_app3(&work, a->root, NULL, 0, b->root, &r)) {
    return work.error;
  }
  if (out == a || out == b) {
    ft_release(a->config, out->root); /* the handle's old reference */
  }
  out->root = r;
  out->config = a->config;
  return DS_OK;
}

static bool ft_scratch(ft_split_ctx_t *s, cfg_t *c, ds_ftree_pred_t pred,
                       void *user) {
  size_t stride = ft_align(c->measure_size);
  size_t bytes = stride + c->measure_size; /* checked at initialization */
  s->work.cfg = c;
  s->work.error = DS_ERR_ALLOC;
  s->pred = pred;
  s->user = user;
  s->acc = (unsigned char *)ds_context_alloc(c->context, bytes ? bytes : 1);
  if (s->acc == NULL) {
    return false;
  }
  s->tmp = s->acc + stride;
  memcpy(s->acc, c->identity, c->measure_size);
  return true;
}

ds_status_t ds_ftree_split(const ds_ftree_t *t, ds_ftree_pred_t pred,
                           void *user, ds_ftree_t *out_left,
                           ds_ftree_t *out_right) {
  cfg_t *c;
  ft_split_ctx_t s;
  ft_t *l, *r, *rr, *root;
  fi_t *x;
  bool ok;
  if (t == NULL || pred == NULL || out_left == NULL || out_right == NULL ||
      t->config == NULL) {
    return DS_ERR_NULL;
  }
  if (out_left == out_right) {
    return DS_ERR_INVALID;
  }
  c = t->config;
  root = t->root;
  if (root == NULL || !pred(ft_m(c, root), user)) {
    if (out_left != t && out_right != t && root != NULL &&
        !ds_ref_retain(&root->refs)) {
      return DS_ERR_OVERFLOW;
    }
    out_left->root = root;
    out_left->config = c;
    out_right->root = NULL;
    out_right->config = c;
    return DS_OK;
  }
  if (!ft_scratch(&s, c, pred, user)) {
    return DS_ERR_ALLOC;
  }
  ok = ft_split_tree(&s, root, &l, &x, &r);
  ds_context_free(c->context, s.acc);
  if (!ok) {
    return s.work.error;
  }
  ok = ft_push_front(&s.work, r, x, &rr);
  ft_release(c, r);
  if (!ok) {
    ft_release(c, l);
    return s.work.error;
  }
  if (out_left == t || out_right == t) {
    ft_release(c, root);
  }
  out_left->root = l;
  out_left->config = c;
  out_right->root = rr;
  out_right->config = c;
  return DS_OK;
}

ds_status_t ds_ftree_lookup_status(const ds_ftree_t *t, ds_ftree_pred_t pred,
                                   void *user, const void **out_elem) {
  cfg_t *c;
  ft_split_ctx_t s;
  fi_t *x;
  if (t == NULL || pred == NULL || out_elem == NULL || t->config == NULL) {
    return DS_ERR_NULL;
  }
  *out_elem = NULL;
  c = t->config;
  if (t->root == NULL || !pred(ft_m(c, t->root), user)) {
    return DS_NOT_FOUND;
  }
  if (!ft_scratch(&s, c, pred, user)) {
    return DS_ERR_ALLOC;
  }
  x = ft_lookup_tree(&s, t->root);
  ds_context_free(c->context, s.acc);
  *out_elem = fi_e(c, x);
  return DS_OK;
}

const void *ds_ftree_lookup(const ds_ftree_t *t, ds_ftree_pred_t pred,
                            void *user) {
  const void *e = NULL;
  return ds_ftree_lookup_status(t, pred, user, &e) == DS_OK ? e : NULL;
}

static bool ft_visit_item(cfg_t *c, fi_t *x, ds_ftree_visit_t visit,
                          void *user) {
  int i;
  if (x->kind == 0) {
    return visit(fi_e(c, x), user);
  }
  for (i = 0; i < x->kind; i++) {
    if (!ft_visit_item(c, x->c[i], visit, user)) {
      return false;
    }
  }
  return true;
}

static bool ft_visit_tree(cfg_t *c, ft_t *t, ds_ftree_visit_t visit,
                          void *user) {
  size_t i;
  if (t == NULL) {
    return true;
  }
  for (i = 0; i < t->npr; i++) {
    if (!ft_visit_item(c, t->pr[i], visit, user)) {
      return false;
    }
  }
  if (!ft_visit_tree(c, t->mid, visit, user)) {
    return false;
  }
  for (i = 0; i < t->nsf; i++) {
    if (!ft_visit_item(c, t->sf[i], visit, user)) {
      return false;
    }
  }
  return true;
}

ds_status_t ds_ftree_visit(const ds_ftree_t *t, ds_ftree_visit_t visit,
                           void *user) {
  if (t == NULL || visit == NULL || t->config == NULL) {
    return DS_ERR_NULL;
  }
  return ft_visit_tree(t->config, t->root, visit, user) ? DS_OK : DS_STOP;
}
