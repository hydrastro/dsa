#include "core/requests.h"
#include <dsa/algorithms/scan.h>
#include <dsa/core/checked.h>
#include <string.h>

#define SCAN_STACK_BYTES 192
#define AT(base, i, es) ((unsigned char *)(base) + (i) * (es))
#define CAT(base, i, es) ((const unsigned char *)(base) + (i) * (es))

typedef struct scan_temps {
  ds_max_align_t stack[SCAN_STACK_BYTES / sizeof(ds_max_align_t) + 1];
  unsigned char *t;
  bool owned;
} scan_temps_t;

static ds_status_t scan_check(const ds_monoid_t *m) {
  if (m == NULL || m->combine == NULL || m->identity == NULL) {
    return DS_ERR_NULL;
  }
  if (m->elem_size == 0) {
    return DS_ERR_INVALID;
  }
  return DS_OK;
}

static ds_status_t scan_temps_get(const ds_monoid_t *m, scan_temps_t *tt) {
  ds_status_t alloc_status;
  if (m->elem_size > (size_t)-1 / DS_SCAN_SCRATCH_ELEMS) {
    return DS_ERR_OVERFLOW;
  }
  tt->owned = false;
  if (m->scratch != NULL) {
    tt->t = (unsigned char *)m->scratch;
    return DS_OK;
  }
  if (m->elem_size <= SCAN_STACK_BYTES / DS_SCAN_SCRATCH_ELEMS) {
    tt->t = (unsigned char *)tt->stack;
    return DS_OK;
  }
  tt->t = (unsigned char *)ds_request_array(
      &alloc_status, m->context, m->elem_size, DS_SCAN_SCRATCH_ELEMS);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  tt->owned = true;
  return DS_OK;
}

static void scan_temps_release(const ds_monoid_t *m, scan_temps_t *tt) {
  if (tt->owned) {
    ds_context_free(m->context, tt->t);
  }
}

static ds_status_t scan_args(const ds_monoid_t *m, const void *in,
                             const void *out, size_t count) {
  ds_status_t st = scan_check(m);
  if (st != DS_OK) {
    return st;
  }
  if (count > 0 && (in == NULL || out == NULL)) {
    return DS_ERR_NULL;
  }
  if (count > (size_t)-1 / m->elem_size) {
    return DS_ERR_OVERFLOW;
  }
  return DS_OK;
}

ds_status_t ds_scan_inclusive(const ds_monoid_t *m, const void *in, void *out,
                              size_t count) {
  size_t es;
  size_t i;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK || count == 0) {
    return st;
  }
  es = m->elem_size;
  if (out != in) {
    memcpy(out, in, es);
  }
  for (i = 1; i < count; i++) {
    m->combine(AT(out, i, es), CAT(out, i - 1, es), CAT(in, i, es), m->user);
  }
  return DS_OK;
}

ds_status_t ds_scan_exclusive(const ds_monoid_t *m, const void *in, void *out,
                              size_t count, void *out_total) {
  scan_temps_t tt;
  unsigned char *acc;
  unsigned char *cur;
  size_t es;
  size_t i;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK) {
    return st;
  }
  if (count == 0) {
    if (out_total != NULL) {
      memmove(out_total, m->identity, m->elem_size);
    }
    return DS_OK;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  es = m->elem_size;
  acc = tt.t;
  cur = tt.t + es;
  memcpy(acc, m->identity, es);
  for (i = 0; i < count; i++) {
    memcpy(cur, CAT(in, i, es), es);
    memcpy(AT(out, i, es), acc, es);
    m->combine(acc, acc, cur, m->user);
  }
  if (out_total != NULL) {
    memcpy(out_total, acc, es);
  }
  scan_temps_release(m, &tt);
  return DS_OK;
}

ds_status_t ds_scan_suffix(const ds_monoid_t *m, const void *in, void *out,
                           size_t count) {
  size_t es;
  size_t i;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK || count == 0) {
    return st;
  }
  es = m->elem_size;
  if (out != in) {
    memcpy(AT(out, count - 1, es), CAT(in, count - 1, es), es);
  }
  for (i = count - 1; i-- > 0;) {
    m->combine(AT(out, i, es), CAT(in, i, es), CAT(out, i + 1, es), m->user);
  }
  return DS_OK;
}

ds_status_t ds_scan_segmented(const ds_monoid_t *m, const void *in, void *out,
                              size_t count, const unsigned char *flags,
                              bool inclusive) {
  scan_temps_t tt;
  unsigned char *acc;
  unsigned char *cur;
  size_t es;
  size_t i;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK) {
    return st;
  }
  if (count == 0) {
    return DS_OK;
  }
  if (flags == NULL) {
    return DS_ERR_NULL;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  es = m->elem_size;
  acc = tt.t;
  cur = tt.t + es;
  for (i = 0; i < count; i++) {
    if (i == 0 || flags[i]) {
      memcpy(acc, m->identity, es);
    }
    memcpy(cur, CAT(in, i, es), es);
    if (inclusive) {
      m->combine(acc, acc, cur, m->user);
      memcpy(AT(out, i, es), acc, es);
    } else {
      memcpy(AT(out, i, es), acc, es);
      m->combine(acc, acc, cur, m->user);
    }
  }
  scan_temps_release(m, &tt);
  return DS_OK;
}

ds_status_t ds_multiprefix(const ds_monoid_t *m, const void *in,
                           const size_t *labels, size_t label_count, void *out,
                           size_t count, void *totals) {
  scan_temps_t tt;
  unsigned char *cur;
  size_t es;
  size_t i;
  size_t lab;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK) {
    return st;
  }
  if ((count > 0 && labels == NULL) || (label_count > 0 && totals == NULL)) {
    return DS_ERR_NULL;
  }
  if (label_count > (size_t)-1 / m->elem_size ||
      count > (size_t)-1 / sizeof(*labels)) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < count; i++) {
    if (labels[i] >= label_count) {
      return DS_ERR_RANGE;
    }
  }
  es = m->elem_size;
  if (count == 0) {
    for (i = 0; i < label_count; i++) {
      memcpy(AT(totals, i, es), m->identity, es);
    }
    return DS_OK;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  cur = tt.t;
  for (i = 0; i < label_count; i++) {
    memcpy(AT(totals, i, es), m->identity, es);
  }
  for (i = 0; i < count; i++) {
    lab = labels[i];
    memcpy(cur, CAT(in, i, es), es);
    memcpy(AT(out, i, es), CAT(totals, lab, es), es);
    m->combine(AT(totals, lab, es), CAT(totals, lab, es), cur, m->user);
  }
  scan_temps_release(m, &tt);
  return DS_OK;
}

typedef struct scan_round {
  const ds_monoid_t *monoid;
  const unsigned char *src;
  unsigned char *dst;
  unsigned char *temporary;
  size_t count;
  size_t stride;
  size_t tasks;
  bool downward;
} scan_round_t;

static void scan_hillis_task(size_t task, void *arg) {
  scan_round_t *round = (scan_round_t *)arg;
  const ds_monoid_t *m = round->monoid;
  size_t begin, end, i, es = m->elem_size;
  ds_executor_chunk(round->count, round->tasks, task, &begin, &end);
  for (i = begin; i < end; i++) {
    if (i >= round->stride) {
      m->combine(AT(round->dst, i, es), CAT(round->src, i - round->stride, es),
                 CAT(round->src, i, es), m->user);
    } else {
      memcpy(AT(round->dst, i, es), CAT(round->src, i, es), es);
    }
  }
}

static bool scan_needs_extra(const ds_executor_t *executor, size_t count) {
  return count > 2 && executor != NULL && executor->run != NULL &&
         executor->run != ds_executor_sequential()->run;
}

ds_status_t ds_scan_hillis_steele_workspace_size(
    const ds_monoid_t *m, size_t count, const ds_executor_t *executor,
    size_t *out_count) {
  ds_status_t st = scan_check(m);
  size_t need = count > 1 ? count : 0;
  if (out_count == NULL) {
    return DS_ERR_NULL;
  }
  if (st != DS_OK) {
    return st;
  }
  if ((scan_needs_extra(executor, count) && !ds_size_add(need, count, &need)) ||
      need > (size_t)-1 / m->elem_size) {
    return DS_ERR_OVERFLOW;
  }
  *out_count = need;
  return DS_OK;
}

static ds_status_t scan_hillis_run(const ds_monoid_t *m, const void *in,
                                   void *out, size_t count, void *scratch,
                                   unsigned char *alternate,
                                   const ds_executor_t *schedule) {
  const unsigned char *src;
  unsigned char *dst;
  size_t bytes = count * m->elem_size;
  size_t d;
  scan_round_t round;
  ds_status_t st = DS_OK;
  src = (const unsigned char *)in;
  dst = (unsigned char *)scratch;
  round.monoid = m;
  round.count = count;
  round.tasks = ds_executor_tasks(schedule, count);
  for (d = 1; d < count; d *= 2) {
    round.stride = d;
    round.src = src;
    round.dst = dst;
    st = ds_executor_run(schedule, round.tasks, scan_hillis_task, &round);
    if (st != DS_OK) {
      break;
    }
    src = dst;
    dst = dst == scratch ? alternate : (unsigned char *)scratch;
    if (d > count / 2) {
      break;
    }
  }
  if (st == DS_OK && src != out) {
    memcpy(out, src, bytes);
  }
  return st;
}

ds_status_t ds_scan_hillis_steele_with_workspace(
    const ds_monoid_t *m, const void *in, void *out, size_t count,
    const ds_executor_t *executor, void *workspace, size_t capacity) {
  ds_executor_t ex;
  size_t need;
  unsigned char *alternate = (unsigned char *)out;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK || count == 0) {
    return st;
  }
  ex = executor == NULL ? *ds_executor_sequential() : *executor;
  st = ds_scan_hillis_steele_workspace_size(m, count, &ex, &need);
  if (st != DS_OK) {
    return st;
  }
  if (capacity < need) {
    return DS_ERR_RANGE;
  }
  if (need != 0 && workspace == NULL) {
    return DS_ERR_NULL;
  }
  if (need > count) {
    alternate = AT(workspace, count, m->elem_size);
  }
  return scan_hillis_run(m, in, out, count, workspace, alternate, &ex);
}

ds_status_t ds_scan_hillis_steele_with(const ds_monoid_t *m, const void *in,
                                       void *out, size_t count, void *scratch,
                                       const ds_executor_t *executor) {
  ds_status_t alloc_status;
  ds_executor_t ex;
  unsigned char *extra = NULL;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK || count == 0) {
    return st;
  }
  if (count > 1 && scratch == NULL) {
    return DS_ERR_NULL;
  }
  ex = executor == NULL ? *ds_executor_sequential() : *executor;
  if (scan_needs_extra(&ex, count)) {
    extra = (unsigned char *)ds_request_array(
        &alloc_status, m->context, count, m->elem_size);
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
  }
  st = scan_hillis_run(m, in, out, count, scratch,
                       extra != NULL ? extra : (unsigned char *)out, &ex);
  ds_context_free(m->context, extra);
  return st;
}

ds_status_t ds_scan_hillis_steele(const ds_monoid_t *m, const void *in,
                                  void *out, size_t count, void *scratch) {
  return ds_scan_hillis_steele_with(m, in, out, count, scratch, NULL);
}

static void scan_blelloch_task(size_t task, void *arg) {
  scan_round_t *r = (scan_round_t *)arg;
  const ds_monoid_t *m = r->monoid;
  size_t begin, end, i, es = m->elem_size;
  unsigned char *tmp = AT(r->temporary, task, es);
  ds_executor_chunk(r->count, r->tasks, task, &begin, &end);
  for (i = begin; i < end; i++) {
    size_t right = (i + 1) * 2 * r->stride - 1, left = right - r->stride;
    if (r->downward) {
      memcpy(tmp, CAT(r->dst, left, es), es);
      memcpy(AT(r->dst, left, es), CAT(r->dst, right, es), es);
      m->combine(AT(r->dst, right, es), CAT(r->dst, right, es), tmp, m->user);
    } else {
      m->combine(AT(r->dst, right, es), CAT(r->dst, left, es),
                 CAT(r->dst, right, es), m->user);
    }
  }
}

static ds_status_t scan_blelloch_layout(const ds_monoid_t *m, size_t count,
                                        const ds_executor_t *executor,
                                        size_t *width, size_t *need) {
  size_t padded = 1, tasks, slots;
  ds_status_t st = scan_check(m);
  if (st != DS_OK) {
    return st;
  }
  if (count == 0) {
    *width = *need = 0;
    return DS_OK;
  }
  while (padded < count) {
    if (padded > (size_t)-1 / 2) {
      return DS_ERR_OVERFLOW;
    }
    padded *= 2;
  }
  tasks = ds_executor_tasks(executor, padded / 2);
  if (!ds_size_add(padded, tasks, &slots) || !ds_size_add(slots, 1, &slots) ||
      slots > (size_t)-1 / m->elem_size) {
    return DS_ERR_OVERFLOW;
  }
  *width = padded;
  *need = slots;
  return DS_OK;
}

ds_status_t ds_scan_blelloch_workspace_size(
    const ds_monoid_t *m, size_t count, const ds_executor_t *executor,
    size_t *out_count) {
  size_t width;
  if (out_count == NULL) {
    return DS_ERR_NULL;
  }
  return scan_blelloch_layout(m, count, executor, &width, out_count);
}

static ds_status_t scan_blelloch_run(
    const ds_monoid_t *m, void *data, size_t count, void *out_total,
    const ds_executor_t *executor, void *workspace, size_t capacity,
    bool allocate) {
  ds_status_t alloc_status;
  scan_round_t r;
  ds_executor_t schedule;
  unsigned char *storage = (unsigned char *)workspace;
  size_t padded, slots, i, d, es;
  ds_status_t st = scan_args(m, data, data, count);
  if (st != DS_OK) {
    return st;
  }
  es = m->elem_size;
  if (count == 0) {
    if (out_total != NULL) {
      memmove(out_total, m->identity, es);
    }
    return DS_OK;
  }
  schedule = executor != NULL ? *executor : *ds_executor_sequential();
  executor = &schedule;
  st = scan_blelloch_layout(m, count, executor, &padded, &slots);
  if (st != DS_OK) {
    return st;
  }
  if (allocate) {
    storage = (unsigned char *)ds_request_array(
        &alloc_status, m->context, slots, es);
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
  } else if (capacity < slots) {
    return DS_ERR_RANGE;
  } else if (storage == NULL) {
    return DS_ERR_NULL;
  }
  memcpy(storage, data, count * es);
  for (i = count; i < padded; i++) {
    memcpy(AT(storage, i, es), m->identity, es);
  }
  r.monoid = m;
  r.dst = storage;
  r.temporary = AT(storage, padded + 1, es);
  r.downward = false;
  for (d = 1; d < padded; d *= 2) {
    r.stride = d;
    r.count = padded / (2 * d);
    r.tasks = ds_executor_tasks(executor, r.count);
    st = ds_executor_run(executor, r.tasks, scan_blelloch_task, &r);
    if (st != DS_OK) {
      goto done;
    }
  }
  memcpy(AT(storage, padded, es), CAT(storage, padded - 1, es), es);
  memcpy(AT(storage, padded - 1, es), m->identity, es);
  r.downward = true;
  for (d = padded / 2; d > 0; d /= 2) {
    r.stride = d;
    r.count = padded / (2 * d);
    r.tasks = ds_executor_tasks(executor, r.count);
    st = ds_executor_run(executor, r.tasks, scan_blelloch_task, &r);
    if (st != DS_OK) {
      goto done;
    }
  }
  memmove(data, storage, count * es);
  if (out_total != NULL) {
    memmove(out_total, CAT(storage, padded, es), es);
  }
done:
  if (allocate) {
    ds_context_free(m->context, storage);
  }
  return st;
}

ds_status_t ds_scan_blelloch_with_workspace(
    const ds_monoid_t *m, void *data, size_t count, void *out_total,
    const ds_executor_t *executor, void *workspace, size_t capacity) {
  return scan_blelloch_run(m, data, count, out_total, executor, workspace,
                           capacity, false);
}

ds_status_t ds_scan_blelloch_with(const ds_monoid_t *m, void *data,
                                  size_t count, void *out_total,
                                  const ds_executor_t *executor) {
  return scan_blelloch_run(m, data, count, out_total, executor, NULL, 0, true);
}

/* Exclusive Blelloch scan of a power-of-two block [s, s + len). */
static void scan_blelloch_block(const ds_monoid_t *m, unsigned char *a,
                                size_t s, size_t len, unsigned char *t) {
  size_t es = m->elem_size;
  size_t d;
  size_t i;
  for (d = 1; d < len; d *= 2) {
    for (i = 2 * d - 1; i < len; i += 2 * d) {
      m->combine(AT(a, s + i, es), CAT(a, s + i - d, es), CAT(a, s + i, es),
                 m->user);
    }
  }
  memcpy(AT(a, s + len - 1, es), m->identity, es);
  for (d = len / 2; d >= 1; d /= 2) {
    for (i = 2 * d - 1; i < len; i += 2 * d) {
      memcpy(t, CAT(a, s + i - d, es), es);
      memcpy(AT(a, s + i - d, es), CAT(a, s + i, es), es);
      m->combine(AT(a, s + i, es), CAT(a, s + i, es), t, m->user);
    }
  }
}

ds_status_t ds_scan_blelloch(const ds_monoid_t *m, void *data, size_t count,
                             void *out_total) {
  scan_temps_t tt;
  unsigned char *a = (unsigned char *)data;
  unsigned char *acc;
  unsigned char *last;
  unsigned char *t;
  size_t es;
  size_t s = 0;
  size_t len;
  size_t j;
  ds_status_t st = scan_args(m, data, data, count);
  if (st != DS_OK) {
    return st;
  }
  if (count == 0) {
    if (out_total != NULL) {
      memmove(out_total, m->identity, m->elem_size);
    }
    return DS_OK;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  es = m->elem_size;
  acc = tt.t;
  last = tt.t + es;
  t = tt.t + 2 * es;
  memcpy(acc, m->identity, es);
  /* blocks of decreasing powers of two (the binary digits of count) */
  len = (size_t)1;
  while (len <= count / 2) {
    len *= 2;
  }
  while (s < count) {
    while (len > count - s) {
      len /= 2;
    }
    memcpy(last, CAT(a, s + len - 1, es), es);
    scan_blelloch_block(m, a, s, len, t);
    /* block total = exclusive prefix of its last element . that element */
    m->combine(last, CAT(a, s + len - 1, es), last, m->user);
    if (s > 0) {
      for (j = s; j < s + len; j++) {
        m->combine(AT(a, j, es), acc, CAT(a, j, es), m->user);
      }
    }
    m->combine(acc, acc, last, m->user);
    s += len;
  }
  if (out_total != NULL) {
    memcpy(out_total, acc, es);
  }
  scan_temps_release(m, &tt);
  return DS_OK;
}

typedef struct scan_accumulator {
  const ds_monoid_t *m;
  unsigned char *value;
} scan_accumulator_t;

static ds_status_t scan_consume(const ds_iter_item_t *item, void *user) {
  scan_accumulator_t *a = (scan_accumulator_t *)user;
  size_t es = a->m->elem_size;
  if (item->value == NULL || item->value_size != es) {
    return DS_ERR_INVALID;
  }
  /* A source may store a record at an unaligned address. */
  memcpy(a->value + es, item->value, es);
  a->m->combine(a->value, a->value, a->value + es, a->m->user);
  return DS_OK;
}

ds_status_t ds_reduce_iter(const ds_monoid_t *m, ds_iter_t *it, void *out) {
  scan_temps_t tt;
  scan_accumulator_t a;
  ds_status_t st = scan_check(m);
  if (st != DS_OK) {
    return st;
  }
  if (it == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  a.m = m;
  a.value = tt.t;
  memcpy(a.value, m->identity, m->elem_size);
  st = ds_iter_for_each(it, scan_consume, &a);
  if (st == DS_OK) {
    memcpy(out, a.value, m->elem_size);
  }
  scan_temps_release(m, &tt);
  return st;
}

ds_status_t ds_reduce(const ds_monoid_t *m, const void *in, size_t count,
                      void *out) {
  scan_temps_t tt;
  size_t es;
  size_t i;
  ds_status_t st = scan_args(m, in, out, count);
  if (st != DS_OK) {
    return st;
  }
  if (out == NULL || (count > 0 && in == NULL)) {
    return DS_ERR_NULL;
  }
  es = m->elem_size;
  if (count == 0) {
    memmove(out, m->identity, es);
    return DS_OK;
  }
  st = scan_temps_get(m, &tt);
  if (st != DS_OK) {
    return st;
  }
  memcpy(tt.t, m->identity, es);
  for (i = 0; i < count; i++) {
    m->combine(tt.t, tt.t, CAT(in, i, es), m->user);
  }
  memmove(out, tt.t, es);
  scan_temps_release(m, &tt);
  return DS_OK;
}

ds_status_t ds_prefix_sums_long(const long *in, long *out, size_t count) {
  size_t i;
  long total = 0;
  if (count == 0) {
    return DS_OK;
  }
  if (in == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (count > (size_t)-1 / sizeof(*in)) {
    return DS_ERR_OVERFLOW;
  }
  /* Preflight once so an overflowing prefix cannot leave a partial sum
   * array, even when replacing the input. */
  for (i = 0; i < count; ++i) {
    if (!ds_long_add(total, in[i], &total)) {
      return DS_ERR_OVERFLOW;
    }
  }
  out[0] = in[0];
  for (i = 1; i < count; ++i) {
    out[i] = out[i - 1] + in[i];
  }
  return DS_OK;
}

void ds_prefix_sums_ulong(const unsigned long *in, unsigned long *out,
                          size_t count) {
  size_t i;
  if (count == 0 || in == NULL || out == NULL) {
    return;
  }
  out[0] = in[0];
  for (i = 1; i < count; i++) {
    out[i] = out[i - 1] + in[i];
  }
}

void ds_prefix_sums_size(const size_t *in, size_t *out, size_t count) {
  size_t i;
  if (count == 0 || in == NULL || out == NULL) {
    return;
  }
  out[0] = in[0];
  for (i = 1; i < count; i++) {
    out[i] = (size_t)(out[i - 1] + 0U + in[i]);
  }
}

void ds_prefix_sums_double(const double *in, double *out, size_t count) {
  size_t i;
  double sum = 0.0;
  double comp = 0.0;
  double x;
  double t;
  if (count == 0 || in == NULL || out == NULL) {
    return;
  }
  for (i = 0; i < count; i++) {
    x = in[i];
    t = sum + x;
    if ((sum < 0 ? -sum : sum) >= (x < 0 ? -x : x)) {
      comp += (sum - t) + x;
    } else {
      comp += (x - t) + sum;
    }
    sum = t;
    out[i] = sum + comp;
  }
}
