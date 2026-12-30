#include "core/requests.h"
#include "core/reset.h"
#include "core/child_index.h"
#include <dsa/core/checked.h>
#include <dsa/core/platform.h>
#include <dsa/structures/louds.h>
#include <limits.h>
#include <string.h>

#define LD_W DS_ULONG_BITS

/* the bits for degrees in level order (validated by the callers) */
static ds_status_t ld_build(ds_louds_t *t, const size_t *degree,
                            const size_t *order, size_t n, size_t bits,
                            const ds_rs_ops_t *ops, ds_context_t *ctx) {
  ds_status_t alloc_status;
  size_t pos = 2;
  size_t v;
  unsigned long *w;
  ds_status_t st;
  w = (unsigned long *)ds_request_zeroed(
      &alloc_status, ctx, bits / LD_W + 1, sizeof(unsigned long));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  w[0] = 1UL; /* the virtual root's "10" */
  for (v = 0; v < n; v++) {
    size_t count = degree[order != NULL ? order[v] : v];
    size_t d;
    for (d = 0; d < count; d++) {
      w[pos / LD_W] |= 1UL << (pos % LD_W);
      pos++;
    }
    pos++;
  }
  st = ds_rs_build(&t->bits, ops, w, bits, ctx);
  ds_context_free(ctx, w);
  if (st != DS_OK) {
    return st;
  }
  t->n = n;
  t->context = ctx;
  return DS_OK;
}

/* every node reached before its degree is read, n - 1 children in all */
static bool ld_valid_degrees(const size_t *degree, size_t n) {
  size_t reached = 1;
  size_t v;
  if (n == 0) {
    return true;
  }
  for (v = 0; v < n; v++) {
    if (v >= reached || degree[v] > n - reached) {
      return false;
    }
    reached += degree[v];
  }
  return reached == n;
}

ds_status_t ds_louds_from_degrees(ds_louds_t *t, const size_t *degree,
                                  size_t n, const ds_rs_ops_t *ops,
                                  ds_context_t *context) {
  size_t bits;
  if (t == NULL || (degree == NULL && n > 0)) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_louds_t, *t);
  if (!ds_size_mul_add(n, 2, 1, &bits) || n > (size_t)-1 / sizeof(*degree)) {
    return DS_ERR_OVERFLOW;
  }
  if (!ld_valid_degrees(degree, n)) {
    return DS_ERR_INVALID;
  }
  return ld_build(t, degree, NULL, n, bits, ops, context);
}

ds_status_t ds_louds_from_parents(ds_louds_t *t, const size_t *parent,
                                  size_t n, size_t *out_number,
                                  const ds_rs_ops_t *ops,
                                  ds_context_t *context) {
  ds_child_index_t children;
  size_t *queue;
  size_t head = 0, tail = 0, bits;
  ds_status_t st;
  if (t == NULL || (parent == NULL && n > 0)) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_louds_t, *t);
  if (!ds_size_mul_add(n, 2, 1, &bits)) {
    return DS_ERR_OVERFLOW;
  }
  if (n == 0) {
    return ld_build(t, NULL, NULL, 0, bits, ops, context);
  }
  st = child_index_init(&children, parent, n, context);
  if (st != DS_OK) {
    return st;
  }
  queue = (size_t *)ds_context_alloc_array(context, n, sizeof(size_t));
  if (queue == NULL) {
    child_index_destroy(&children, context);
    return DS_ERR_ALLOC;
  }
  queue[tail++] = children.root;
  while (head < tail) {
    size_t v = queue[head++];
    size_t first = tail;
    size_t c;
    for (c = children.first[v]; c != DS_LOUDS_NONE; c = children.next[c]) {
      queue[tail++] = c;
    }
    /* Store the degree where the consumed child list began. */
    children.first[v] = tail - first;
  }
  if (tail != n) {
    st = DS_ERR_INVALID;
  } else {
    st = ld_build(t, children.first, queue, n, bits, ops, context);
  }
  if (st == DS_OK && out_number != NULL) {
    size_t v;
    for (v = 0; v < n; v++) {
      out_number[queue[v]] = v;
    }
  }
  ds_context_free(context, queue);
  child_index_destroy(&children, context);
  return st;
}

void ds_louds_destroy(ds_louds_t *t) {
  if (t == NULL) {
    return;
  }
  ds_rs_destroy(&t->bits);
  DS_RESET_OBJECT(ds_louds_t, *t);
}

size_t ds_louds_size(const ds_louds_t *t) { return t == NULL ? 0 : t->n; }

/* the 0 ending v's list of children */
static size_t ld_end(const ds_louds_t *t, size_t v) {
  return ds_rs_select0(&t->bits, v + 1);
}

size_t ds_louds_degree(const ds_louds_t *t, size_t v) {
  if (t == NULL || v >= t->n) {
    return 0;
  }
  return ld_end(t, v) - ds_rs_select0(&t->bits, v) - 1;
}

bool ds_louds_is_leaf(const ds_louds_t *t, size_t v) {
  if (t == NULL || v >= t->n) {
    return true;
  }
  return !ds_rs_access(&t->bits, ds_rs_select0(&t->bits, v) + 1);
}

size_t ds_louds_child(const ds_louds_t *t, size_t v, size_t j) {
  size_t s;
  if (t == NULL || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  s = ds_rs_select0(&t->bits, v);
  if (j >= ld_end(t, v) - s - 1) {
    return DS_LOUDS_NONE;
  }
  return s - v + j;
}

size_t ds_louds_first_child(const ds_louds_t *t, size_t v) {
  size_t s;
  if (t == NULL || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  s = ds_rs_select0(&t->bits, v);
  return ds_rs_access(&t->bits, s + 1) ? s - v : DS_LOUDS_NONE;
}

size_t ds_louds_last_child(const ds_louds_t *t, size_t v) {
  size_t e;
  if (t == NULL || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  e = ld_end(t, v);
  /* the bit before the ending 0 is a child's 1, unless the list is empty */
  return ds_rs_access(&t->bits, e - 1) ? e - v - 2 : DS_LOUDS_NONE;
}

size_t ds_louds_parent(const ds_louds_t *t, size_t v) {
  if (t == NULL || v == 0 || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  return ds_rs_select1(&t->bits, v) - v - 1;
}

size_t ds_louds_next_sibling(const ds_louds_t *t, size_t v) {
  if (t == NULL || v == 0 || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  return ds_rs_access(&t->bits, ds_rs_select1(&t->bits, v) + 1)
             ? v + 1
             : DS_LOUDS_NONE;
}

size_t ds_louds_prev_sibling(const ds_louds_t *t, size_t v) {
  if (t == NULL || v == 0 || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  return ds_rs_access(&t->bits, ds_rs_select1(&t->bits, v) - 1)
             ? v - 1
             : DS_LOUDS_NONE;
}

size_t ds_louds_child_rank(const ds_louds_t *t, size_t v) {
  size_t p;
  if (t == NULL || v == 0 || v >= t->n) {
    return 0;
  }
  p = ds_rs_select1(&t->bits, v);
  return p - ds_rs_select0(&t->bits, p - v - 1) - 1;
}

size_t ds_louds_depth(const ds_louds_t *t, size_t v) {
  size_t d = 0;
  if (t == NULL || v >= t->n) {
    return 0;
  }
  while (v != 0) {
    v = ds_rs_select1(&t->bits, v) - v - 1;
    d++;
  }
  return d;
}

size_t ds_louds_child_label(const ds_louds_t *t, size_t v,
                            const unsigned char *labels, unsigned char label) {
  size_t s;
  size_t lo;
  size_t hi;
  size_t end;
  if (t == NULL || labels == NULL || v >= t->n) {
    return DS_LOUDS_NONE;
  }
  s = ds_rs_select0(&t->bits, v);
  lo = s - v;                        /* the first child */
  end = lo + (ld_end(t, v) - s - 1); /* past the last */
  hi = end;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (labels[mid] < label) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < end && labels[lo] == label ? lo : DS_LOUDS_NONE;
}

size_t ds_louds_bytes(const ds_louds_t *t) {
  return t == NULL ? 0 : sizeof(*t) + ds_rs_bytes(&t->bits);
}
