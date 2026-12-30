#include "core/requests.h"
#include "core/callback.h"
#include "core/reset.h"
#include <dsa/core/platform.h>
#include <dsa/structures/yfast_trie.h>
#include <limits.h>
#include <string.h>

#define YF_MAXBITS DS_ULONG_BITS

/* Grow only when there are no free IDs, so the new free list starts
 * empty. If either allocation fails, both original arrays stay valid. */
static ds_status_t yf_grow(ds_yfast_t *t) {
  ds_status_t alloc_status;
  size_t capacity = t->bucket_capacity;
  size_t *ids;
  void **buckets;
  size_t stride = sizeof(*ids) > sizeof(*buckets) ? sizeof(*ids)
                                                  : sizeof(*buckets);
  if (capacity > ((size_t)-1) / 2) {
    return DS_ERR_OVERFLOW;
  }
  capacity = capacity == 0 ? 8 : capacity * 2;
  if (capacity > ((size_t)-1) / stride) {
    return DS_ERR_OVERFLOW;
  }
  ids = (size_t *)ds_request_array(
      &alloc_status, t->context, capacity, sizeof(*ids));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  buckets = (void **)ds_request_resize(
      &alloc_status, t->context, t->buckets, t->nbuckets * sizeof(*buckets),
      capacity * sizeof(*buckets), 1);
  if (alloc_status != DS_OK) {
    ds_context_free(t->context, ids);
    return alloc_status;
  }
  ds_context_free(t->context, t->free_ids);
  t->buckets = buckets;
  t->free_ids = ids;
  t->bucket_capacity = capacity;
  return DS_OK;
}

static ds_status_t yf_new_bucket(ds_yfast_t *t, size_t *out) {
  ds_status_t alloc_status;
  size_t id;
  void *b;
  ds_status_t st;
  size_t bytes = t->bucket_ops->instance_size;
  b = ds_request_array(&alloc_status, t->context, bytes != 0 ? bytes : 1, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  st = ds_callback_status(t->bucket_ops->init(b, t->value_size, t->context));
  if (st != DS_OK) {
    ds_context_free(t->context, b);
    return st;
  }
  if (t->nfree > 0) {
    id = t->free_ids[--t->nfree];
  } else {
    if (t->nbuckets == t->bucket_capacity) {
      st = yf_grow(t);
      if (st != DS_OK) {
        t->bucket_ops->destroy(b);
        ds_context_free(t->context, b);
        return st;
      }
    }
    id = t->nbuckets++;
  }
  t->buckets[id] = b;
  *out = id;
  return DS_OK;
}

static void yf_free_bucket(ds_yfast_t *t, size_t id) {
  t->bucket_ops->destroy(t->buckets[id]);
  ds_context_free(t->context, t->buckets[id]);
  t->buckets[id] = NULL;
  t->free_ids[t->nfree++] = id;
}

ds_status_t ds_yfast_init_buckets(ds_yfast_t *t, unsigned bits,
                                  size_t value_size, const ds_map_ops_t *ops,
                                  const ds_ordered_ops_t *bucket_ops,
                                  ds_context_t *context) {
  ds_status_t st;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_yfast_t, *t);
  if (bits == 0 || bits > YF_MAXBITS ||
      ds_ordered_check_ops(bucket_ops) != DS_OK) {
    return DS_ERR_INVALID;
  }
  st = ds_xfast_init(&t->reps, bits, sizeof(size_t), ops, context);
  if (st != DS_OK) {
    return st;
  }
  t->bits = bits;
  t->value_size = value_size;
  t->target = bits < 4 ? 4 : bits;
  t->context = context != NULL ? context : ds_default_context();
  t->bucket_ops = bucket_ops != NULL ? bucket_ops : ds_ordered_array_ops();
  return DS_OK;
}

ds_status_t ds_yfast_init(ds_yfast_t *t, unsigned bits, size_t value_size,
                          const ds_map_ops_t *ops, ds_context_t *context) {
  return ds_yfast_init_buckets(t, bits, value_size, ops, NULL, context);
}

void ds_yfast_destroy(ds_yfast_t *t) {
  size_t i;
  if (t == NULL || t->bucket_ops == NULL) {
    return;
  }
  for (i = 0; i < t->nbuckets; i++) {
    if (t->buckets[i] != NULL) {
      t->bucket_ops->destroy(t->buckets[i]);
      ds_context_free(t->context, t->buckets[i]);
    }
  }
  ds_context_free(t->context, t->buckets);
  ds_context_free(t->context, t->free_ids);
  ds_xfast_destroy(&t->reps);
  DS_RESET_OBJECT(ds_yfast_t, *t);
}

size_t ds_yfast_size(const ds_yfast_t *t) { return t == NULL ? 0 : t->count; }

size_t ds_yfast_buckets(const ds_yfast_t *t) {
  return t == NULL ? 0 : ds_xfast_size(&t->reps);
}

static bool yf_in_range(const ds_yfast_t *t, unsigned long x) {
  return t->bits >= YF_MAXBITS || (x >> t->bits) == 0;
}

static unsigned long yf_top(const ds_yfast_t *t) {
  return t->bits >= YF_MAXBITS ? (unsigned long)-1 : (1UL << t->bits) - 1;
}

/* the bucket id stored with representative rep, copied out: the x-fast
 * trie's value slots are only as aligned as its map keeps values */
static size_t yf_rep_id(const ds_yfast_t *t, unsigned long rep) {
  size_t id = 0;
  const void *v = ds_xfast_find(&t->reps, rep);
  if (v != NULL) {
    memcpy(&id, v, sizeof(id));
  }
  return id;
}

/* bucket covering x, its representative and id (count of reps > 0) */
static void *yf_bucket_of(const ds_yfast_t *t, unsigned long x,
                          unsigned long *rep, size_t *id) {
  unsigned long r = 0;
  (void)ds_xfast_floor(&t->reps, x, &r); /* rep 0 always exists */
  *rep = r;
  *id = yf_rep_id(t, r);
  return t->buckets[*id];
}

/* move the upper half of bucket id into a new bucket. The new
 * representative goes into the X-fast trie first, so a failing split is
 * undone by removing it again. */
static ds_status_t yf_split(ds_yfast_t *t, size_t id) {
  const ds_ordered_ops_t *ops = t->bucket_ops;
  size_t nid;
  unsigned long mid;
  ds_status_t st;
  st = ops->select(t->buckets[id], ops->size(t->buckets[id]) / 2, &mid);
  if (st != DS_OK) {
    return ds_callback_status(st);
  }
  /* A bogus selection must never replace a live representative. */
  if (!yf_in_range(t, mid) || ds_xfast_find(&t->reps, mid) != NULL ||
      ops->find(t->buckets[id], mid) == NULL) {
    return DS_ERR_CALLBACK;
  }
  st = yf_new_bucket(t, &nid);
  if (st != DS_OK) {
    return st;
  }
  st = ds_xfast_insert(&t->reps, mid, &nid);
  if (st != DS_OK) {
    yf_free_bucket(t, nid);
    return st;
  }
  st = ds_callback_status(ops->split(t->buckets[id], mid, t->buckets[nid]));
  if (st != DS_OK) {
    (void)ds_xfast_remove(&t->reps, mid, NULL);
    yf_free_bucket(t, nid);
  }
  return st;
}

ds_status_t ds_yfast_insert(ds_yfast_t *t, unsigned long key,
                            const void *value) {
  const ds_ordered_ops_t *ops;
  unsigned long rep;
  size_t id;
  void *b;
  ds_status_t st;
  if (t == NULL || (t->value_size > 0 && value == NULL)) {
    return DS_ERR_NULL;
  }
  if (!yf_in_range(t, key)) {
    return DS_ERR_RANGE;
  }
  ops = t->bucket_ops;
  if (t->count == (size_t)-1 && ds_yfast_find(t, key) == NULL) {
    return DS_ERR_OVERFLOW;
  }
  if (ds_xfast_size(&t->reps) == 0) {
    unsigned long zero = 0;
    st = yf_new_bucket(t, &id);
    if (st == DS_OK) {
      st = ds_xfast_insert(&t->reps, zero, &id);
      if (st != DS_OK) {
        yf_free_bucket(t, id);
      }
    }
    if (st != DS_OK) {
      return st;
    }
  }
  b = yf_bucket_of(t, key, &rep, &id);
  st = ops->insert(b, key, value);
  if (st != DS_OK) {
    return st == DS_EXISTS ? st : ds_callback_status(st);
  }
  t->count++;
  if (ops->size(b) > 2 * t->target) {
    (void)yf_split(t, id); /* on failure the bucket just stays larger */
  }
  return DS_OK;
}

ds_status_t ds_yfast_remove(ds_yfast_t *t, unsigned long key,
                            void *out_value) {
  const ds_ordered_ops_t *ops;
  unsigned long rep;
  size_t id;
  void *b;
  ds_status_t st;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  if (!yf_in_range(t, key) || t->count == 0) {
    return DS_NOT_FOUND;
  }
  ops = t->bucket_ops;
  b = yf_bucket_of(t, key, &rep, &id);
  st = ops->remove(b, key, t->value_size > 0 ? out_value : NULL);
  if (st != DS_OK) {
    return st == DS_NOT_FOUND ? st : ds_callback_status(st);
  }
  t->count--;
  if (ops->size(b) < t->target / 2 && ds_xfast_size(&t->reps) > 1) {
    /* merge the higher of two neighbouring buckets into the lower one */
    unsigned long other, lo_rep, hi_rep;
    size_t lo_id, hi_id;
    if (ds_xfast_successor(&t->reps, rep, &other) == DS_OK) {
      lo_rep = rep;
      hi_rep = other;
    } else {
      (void)ds_xfast_predecessor(&t->reps, rep, &other);
      lo_rep = other;
      hi_rep = rep;
    }
    lo_id = yf_rep_id(t, lo_rep);
    hi_id = yf_rep_id(t, hi_rep);
    if (ops->join(t->buckets[lo_id], t->buckets[hi_id]) == DS_OK) {
      (void)ds_xfast_remove(&t->reps, hi_rep, NULL);
      yf_free_bucket(t, hi_id);
      if (ops->size(t->buckets[lo_id]) > 2 * t->target) {
        (void)yf_split(t, lo_id);
      }
    }
  }
  return DS_OK;
}

void *ds_yfast_find(const ds_yfast_t *t, unsigned long key) {
  unsigned long rep;
  size_t id;
  if (t == NULL || t->count == 0 || !yf_in_range(t, key)) {
    return NULL;
  }
  return t->bucket_ops->find(yf_bucket_of(t, key, &rep, &id), key);
}

ds_status_t ds_yfast_floor(const ds_yfast_t *t, unsigned long x,
                           unsigned long *out) {
  unsigned long rep;
  size_t id;
  void *b;
  if (t == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (t->count == 0) {
    return DS_NOT_FOUND;
  }
  if (!yf_in_range(t, x)) {
    x = yf_top(t);
  }
  b = yf_bucket_of(t, x, &rep, &id);
  for (;;) {
    ds_status_t st = t->bucket_ops->floor(b, x, out);
    if (st != DS_NOT_FOUND) {
      return ds_callback_status(st);
    }
    /* nothing <= x here: the previous bucket's maximum */
    if (ds_xfast_predecessor(&t->reps, rep, &rep) != DS_OK) {
      return DS_NOT_FOUND;
    }
    b = t->buckets[yf_rep_id(t, rep)];
    x = yf_top(t);
  }
}

ds_status_t ds_yfast_ceiling(const ds_yfast_t *t, unsigned long x,
                             unsigned long *out) {
  unsigned long rep;
  size_t id;
  void *b;
  if (t == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (t->count == 0 || !yf_in_range(t, x)) {
    return DS_NOT_FOUND;
  }
  b = yf_bucket_of(t, x, &rep, &id);
  for (;;) {
    ds_status_t st = t->bucket_ops->ceiling(b, x, out);
    if (st != DS_NOT_FOUND) {
      return ds_callback_status(st);
    }
    if (ds_xfast_successor(&t->reps, rep, &rep) != DS_OK) {
      return DS_NOT_FOUND;
    }
    b = t->buckets[yf_rep_id(t, rep)];
    x = 0;
  }
}

ds_status_t ds_yfast_predecessor(const ds_yfast_t *t, unsigned long x,
                                 unsigned long *out) {
  if (t == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (x == 0) {
    return DS_NOT_FOUND;
  }
  return ds_yfast_floor(t, x - 1, out);
}

ds_status_t ds_yfast_successor(const ds_yfast_t *t, unsigned long x,
                               unsigned long *out) {
  if (t == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (x == (unsigned long)-1 || !yf_in_range(t, x + 1)) {
    return DS_NOT_FOUND;
  }
  return ds_yfast_ceiling(t, x + 1, out);
}

ds_status_t ds_yfast_min(const ds_yfast_t *t, unsigned long *out) {
  return ds_yfast_ceiling(t, 0, out);
}

ds_status_t ds_yfast_max(const ds_yfast_t *t, unsigned long *out) {
  if (t == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  return ds_yfast_floor(t, yf_top(t), out);
}
