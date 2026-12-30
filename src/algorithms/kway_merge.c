#include "core/requests.h"
#include "core/array_span.h"
#include <dsa/core/checked.h>
#include <dsa/algorithms/kway_merge.h>
#include <string.h>

#define KM_SIZE_MAX ((size_t)-1)

/* Layout: tree (2k size_t) | values (k * es) | alive (k bytes). */
static int km_layout(size_t k, size_t es, size_t *out_values,
                     size_t *out_alive, size_t *out_total) {
  size_t tree;
  size_t values;
  size_t n = k == 0 ? 1 : k;
  if (!ds_size_mul(n, 2 * sizeof(size_t), &tree) ||
      !ds_size_align(tree, DS_MAX_ALIGN, &tree) ||
      !ds_size_mul(n, es, &values) ||
      !ds_size_add(tree, values, out_alive) ||
      !ds_size_add(*out_alive, n, out_total)) {
    return 0;
  }
  *out_values = tree;
  return 1;
}

size_t ds_tournament_buffer_size(size_t players, size_t elem_size) {
  size_t v;
  size_t a;
  size_t total;
  if (elem_size == 0 || !km_layout(players, elem_size, &v, &a, &total)) {
    return 0;
  }
  return total;
}

static void km_attach(ds_tournament_t *t, const ds_tournament_config_t *config,
                      void *buffer) {
  size_t v = 0;
  size_t a = 0;
  size_t total = 0;
  km_layout(config->players, config->elem_size, &v, &a, &total);
  t->config = *config;
  t->tree = (size_t *)buffer;
  t->values = (unsigned char *)buffer + v;
  t->alive = (unsigned char *)buffer + a;
  memset(t->alive, 0, config->players);
}

static ds_status_t km_check_config(const ds_tournament_config_t *config) {
  if (config == NULL || config->compare == NULL) {
    return DS_ERR_NULL;
  }
  if (config->elem_size == 0 || (config->kind != DS_TOURNAMENT_LOSER &&
                                 config->kind != DS_TOURNAMENT_WINNER)) {
    return DS_ERR_INVALID;
  }
  return DS_OK;
}

ds_status_t ds_tournament_init(ds_tournament_t *t,
                               const ds_tournament_config_t *config,
                               ds_context_t *context) {
  ds_status_t alloc_status;
  size_t size;
  void *block;
  ds_status_t st;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  st = km_check_config(config);
  if (st != DS_OK) {
    return st;
  }
  size = ds_tournament_buffer_size(config->players, config->elem_size);
  if (size == 0) {
    return DS_ERR_OVERFLOW;
  }
  block = ds_request_array(&alloc_status, context, size, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  km_attach(t, config, block);
  t->block = block;
  t->context = context != NULL ? context : ds_default_context();
  return DS_OK;
}

ds_status_t ds_tournament_init_buffer(ds_tournament_t *t,
                                      const ds_tournament_config_t *config,
                                      void *buffer, size_t buffer_size) {
  size_t size;
  ds_status_t st;
  if (t == NULL || buffer == NULL) {
    return DS_ERR_NULL;
  }
  st = km_check_config(config);
  if (st != DS_OK) {
    return st;
  }
  size = ds_tournament_buffer_size(config->players, config->elem_size);
  if (size == 0 || buffer_size < size) {
    return DS_ERR_OVERFLOW;
  }
  km_attach(t, config, buffer);
  t->block = NULL;
  t->context = NULL;
  return DS_OK;
}

void ds_tournament_destroy(ds_tournament_t *t) {
  if (t == NULL) {
    return;
  }
  if (t->block != NULL) {
    ds_context_free(t->context, t->block);
  }
  t->block = NULL;
  t->tree = NULL;
  t->values = NULL;
  t->alive = NULL;
}

void *ds_tournament_slot(ds_tournament_t *t, size_t player) {
  if (t == NULL || player >= t->config.players) {
    return NULL;
  }
  return t->values + player * t->config.elem_size;
}

void ds_tournament_set_alive(ds_tournament_t *t, size_t player, bool alive) {
  if (t != NULL && player < t->config.players) {
    t->alive[player] = (unsigned char)(alive ? 1 : 0);
  }
}

bool ds_tournament_is_alive(const ds_tournament_t *t, size_t player) {
  return t != NULL && player < t->config.players && t->alive[player] != 0;
}

/* True when player a beats player b. */
static bool km_beats(const ds_tournament_t *t, size_t a, size_t b) {
  int c;
  if (t->alive[a] != t->alive[b]) {
    return t->alive[a] != 0;
  }
  if (!t->alive[a]) {
    return a < b;
  }
  c = t->config.compare(t->values + a * t->config.elem_size,
                        t->values + b * t->config.elem_size, t->config.user);
  if (c != 0) {
    return c < 0;
  }
  return a < b;
}

/* Winner of the subtree at node c (leaves are k + player). The loser
 * tree keeps internal winners at tree[k + c - 1] while building. */
static size_t km_child_winner(const ds_tournament_t *t, size_t c) {
  size_t k = t->config.players;
  if (c >= k) {
    return c - k;
  }
  return t->config.kind == DS_TOURNAMENT_LOSER ? t->tree[k + c - 1]
                                               : t->tree[c];
}

void ds_tournament_build(ds_tournament_t *t) {
  size_t k = t->config.players;
  size_t i;
  size_t l;
  size_t r;
  if (k == 0) {
    return;
  }
  for (i = k - 1; i >= 1; i--) {
    l = km_child_winner(t, 2 * i);
    r = km_child_winner(t, 2 * i + 1);
    if (t->config.kind == DS_TOURNAMENT_LOSER) {
      if (km_beats(t, l, r)) {
        t->tree[k + i - 1] = l;
        t->tree[i] = r;
      } else {
        t->tree[k + i - 1] = r;
        t->tree[i] = l;
      }
    } else {
      t->tree[i] = km_beats(t, l, r) ? l : r;
    }
  }
  t->tree[0] = k > 1 ? km_child_winner(t, 1) : 0;
}

size_t ds_tournament_winner(const ds_tournament_t *t) {
  if (t->config.players == 0 || !t->alive[t->tree[0]]) {
    return DS_TOURNAMENT_NONE;
  }
  return t->tree[0];
}

void ds_tournament_replay(ds_tournament_t *t, size_t player) {
  size_t k = t->config.players;
  size_t pos = (k + player) / 2;
  size_t w = player;
  size_t tmp;
  size_t l;
  size_t r;
  if (player >= k) {
    return;
  }
  if (k <= 1) {
    t->tree[0] = 0;
    return;
  }
  if (t->config.kind == DS_TOURNAMENT_LOSER) {
    if (player != t->tree[0]) {
      /* the losers on the path only know about the old winner */
      ds_tournament_build(t);
      return;
    }
    while (pos >= 1) {
      if (km_beats(t, t->tree[pos], w)) {
        tmp = t->tree[pos];
        t->tree[pos] = w;
        w = tmp;
      }
      pos /= 2;
    }
    t->tree[0] = w;
    return;
  }
  while (pos >= 1) {
    l = 2 * pos >= k ? 2 * pos - k : t->tree[2 * pos];
    r = 2 * pos + 1 >= k ? 2 * pos + 1 - k : t->tree[2 * pos + 1];
    t->tree[pos] = km_beats(t, l, r) ? l : r;
    pos /= 2;
  }
  t->tree[0] = t->tree[1];
}

/* ---- k-way merge ---------------------------------------------------- */

size_t ds_kway_merge_buffer_size(size_t ways, size_t elem_size,
                                 ds_merge_policy_t policy) {
  (void)policy;
  return ds_tournament_buffer_size(ways, elem_size);
}

static void km_heap_sift_down(const ds_tournament_t *t, size_t *heap, size_t n,
                              size_t i) {
  size_t child;
  size_t tmp;
  for (;;) {
    child = 2 * i + 1;
    if (child >= n) {
      return;
    }
    if (child + 1 < n && km_beats(t, heap[child + 1], heap[child])) {
      child++;
    }
    if (!km_beats(t, heap[child], heap[i])) {
      return;
    }
    tmp = heap[i];
    heap[i] = heap[child];
    heap[child] = tmp;
    i = child;
  }
}

static ds_status_t km_fetch(ds_tournament_t *t, ds_merge_next_func_t next,
                            size_t source, void *user) {
  ds_status_t st = next(source, ds_tournament_slot(t, source), user);
  if (st == DS_OK) {
    t->alive[source] = 1;
    return DS_OK;
  }
  t->alive[source] = 0;
  return st == DS_NOT_FOUND ? DS_OK : st;
}

static ds_status_t km_run(ds_tournament_t *t, ds_merge_policy_t policy,
                          ds_merge_next_func_t next, ds_merge_emit_func_t emit,
                          void *user, size_t *out_count) {
  size_t k = t->config.players;
  size_t es = t->config.elem_size;
  size_t i;
  size_t j;
  size_t w;
  size_t n;
  size_t first;
  size_t count = 0;
  size_t *order = t->tree;
  ds_status_t st = DS_OK;
  for (i = 0; i < k; i++) {
    st = km_fetch(t, next, i, user);
    if (st != DS_OK) {
      return st;
    }
  }
  switch (policy) {
  case DS_MERGE_LOSER_TREE:
  case DS_MERGE_WINNER_TREE:
    ds_tournament_build(t);
    for (;;) {
      w = ds_tournament_winner(t);
      if (w == DS_TOURNAMENT_NONE) {
        break;
      }
      if (count == KM_SIZE_MAX) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      st = emit(t->values + w * es, w, user);
      if (st != DS_OK) {
        break;
      }
      count++;
      st = km_fetch(t, next, w, user);
      if (st != DS_OK) {
        break;
      }
      ds_tournament_replay(t, w);
    }
    break;
  case DS_MERGE_HEAP:
    n = 0;
    for (i = 0; i < k; i++) {
      if (t->alive[i]) {
        order[n++] = i;
      }
    }
    for (i = n / 2; i-- > 0;) {
      km_heap_sift_down(t, order, n, i);
    }
    while (n > 0) {
      w = order[0];
      if (count == KM_SIZE_MAX) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      st = emit(t->values + w * es, w, user);
      if (st != DS_OK) {
        break;
      }
      count++;
      st = km_fetch(t, next, w, user);
      if (st != DS_OK) {
        break;
      }
      if (!t->alive[w]) {
        order[0] = order[--n];
      }
      km_heap_sift_down(t, order, n, 0);
    }
    break;
  case DS_MERGE_IDEAL:
    n = 0;
    for (i = 0; i < k; i++) {
      if (!t->alive[i]) {
        continue;
      }
      j = n;
      while (j > 0 && km_beats(t, i, order[j - 1])) {
        order[j] = order[j - 1];
        j--;
      }
      order[j] = i;
      n++;
    }
    first = 0;
    while (first < n) {
      w = order[first];
      if (count == KM_SIZE_MAX) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      st = emit(t->values + w * es, w, user);
      if (st != DS_OK) {
        break;
      }
      count++;
      st = km_fetch(t, next, w, user);
      if (st != DS_OK) {
        break;
      }
      if (!t->alive[w]) {
        first++;
        continue;
      }
      j = first + 1;
      while (j < n && km_beats(t, order[j], w)) {
        order[j - 1] = order[j];
        j++;
      }
      order[j - 1] = w;
    }
    break;
  case DS_MERGE_LINEAR:
    for (;;) {
      w = DS_TOURNAMENT_NONE;
      for (i = 0; i < k; i++) {
        if (t->alive[i] && (w == DS_TOURNAMENT_NONE || km_beats(t, i, w))) {
          w = i;
        }
      }
      if (w == DS_TOURNAMENT_NONE) {
        break;
      }
      if (count == KM_SIZE_MAX) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      st = emit(t->values + w * es, w, user);
      if (st != DS_OK) {
        break;
      }
      count++;
      st = km_fetch(t, next, w, user);
      if (st != DS_OK) {
        break;
      }
    }
    break;
  default:
    return DS_ERR_INVALID;
  }
  if (out_count != NULL) {
    *out_count = count;
  }
  return st;
}

ds_status_t ds_kway_merge(const ds_kway_merge_config_t *config,
                          ds_merge_next_func_t next, ds_merge_emit_func_t emit,
                          size_t *out_count, ds_context_t *context) {
  ds_tournament_config_t tc;
  ds_tournament_t t;
  ds_status_t st;
  if (config == NULL || next == NULL || emit == NULL) {
    return DS_ERR_NULL;
  }
  if (config->policy < DS_MERGE_LOSER_TREE ||
      config->policy > DS_MERGE_LINEAR) {
    return DS_ERR_INVALID;
  }
  if (out_count != NULL) {
    *out_count = 0;
  }
  tc.players = config->ways;
  tc.elem_size = config->elem_size;
  tc.compare = config->compare;
  tc.user = config->user;
  tc.kind = config->policy == DS_MERGE_WINNER_TREE ? DS_TOURNAMENT_WINNER
                                                   : DS_TOURNAMENT_LOSER;
  if (config->buffer != NULL) {
    st = ds_tournament_init_buffer(&t, &tc, config->buffer,
                                   config->buffer_size);
  } else {
    st = ds_tournament_init(&t, &tc, context);
  }
  if (st != DS_OK) {
    return st;
  }
  st = km_run(&t, config->policy, next, emit, config->user, out_count);
  ds_tournament_destroy(&t);
  return st;
}

typedef struct km_arrays {
  const void *const *arrays;
  const size_t *counts;
  size_t *pos;
  size_t es;
  unsigned char *out;
  ds_compare_func_t compare;
  void *user;
} km_arrays_t;

static int km_arrays_compare(const void *a, const void *b, void *user) {
  const km_arrays_t *s = (const km_arrays_t *)user;
  return s->compare(a, b, s->user);
}

static ds_status_t km_arrays_next(size_t source, void *out, void *user) {
  km_arrays_t *s = (km_arrays_t *)user;
  if (s->pos[source] >= s->counts[source]) {
    return DS_NOT_FOUND;
  }
  memcpy(out,
         (const unsigned char *)s->arrays[source] + s->pos[source] * s->es,
         s->es);
  s->pos[source]++;
  return DS_OK;
}

static ds_status_t km_arrays_emit(const void *elem, size_t source,
                                  void *user) {
  km_arrays_t *s = (km_arrays_t *)user;
  (void)source;
  memcpy(s->out, elem, s->es);
  s->out += s->es;
  return DS_OK;
}

static ds_status_t km_check_arrays(const void *const *arrays,
                                   const size_t *counts, size_t runs,
                                   size_t es, const void *out) {
  size_t i;
  size_t total = 0;
  size_t limit = KM_SIZE_MAX / es;
  if (!ds_span_fits(runs, sizeof(*arrays)) ||
      !ds_span_fits(runs, sizeof(*counts))) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < runs; i++) {
    if (counts[i] > limit - total) {
      return DS_ERR_OVERFLOW;
    }
    if (counts[i] != 0 && arrays[i] == NULL) {
      return DS_ERR_NULL;
    }
    total += counts[i];
  }
  return total != 0 && out == NULL ? DS_ERR_NULL : DS_OK;
}

ds_status_t ds_kway_merge_arrays(const void *const *arrays,
                                 const size_t *counts, size_t ways,
                                 size_t elem_size, ds_compare_func_t compare,
                                 void *user, ds_merge_policy_t policy,
                                 void *out, ds_context_t *context) {
  ds_status_t alloc_status;
  km_arrays_t s;
  ds_kway_merge_config_t cfg;
  ds_status_t st;
  if (compare == NULL || (ways > 0 && (arrays == NULL || counts == NULL))) {
    return DS_ERR_NULL;
  }
  if (elem_size == 0) {
    return DS_ERR_INVALID;
  }
  if (policy < DS_MERGE_LOSER_TREE || policy > DS_MERGE_LINEAR) {
    return DS_ERR_INVALID;
  }
  if (ways == 0) {
    return DS_OK;
  }
  if (ds_tournament_buffer_size(ways, elem_size) == 0) {
    return DS_ERR_OVERFLOW;
  }
  st = km_check_arrays(arrays, counts, ways, elem_size, out);
  if (st != DS_OK) {
    return st;
  }
  s.pos = (size_t *)ds_request_zeroed(
      &alloc_status, context, ways, sizeof(size_t));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  s.arrays = arrays;
  s.counts = counts;
  s.es = elem_size;
  s.out = (unsigned char *)out;
  s.compare = compare;
  s.user = user;
  cfg.ways = ways;
  cfg.elem_size = elem_size;
  cfg.compare = km_arrays_compare;
  cfg.user = &s;
  cfg.policy = policy;
  cfg.buffer = NULL;
  cfg.buffer_size = 0;
  st = ds_kway_merge(&cfg, km_arrays_next, km_arrays_emit, NULL, context);
  ds_context_free(context, s.pos);
  return st;
}

/* ---- optimal merge pattern ------------------------------------------ */

typedef struct km_run_entry {
  size_t length;
  size_t id;
} km_run_entry_t;

static bool km_run_less(const km_run_entry_t *a, const km_run_entry_t *b) {
  if (a->length != b->length) {
    return a->length < b->length;
  }
  return a->id < b->id;
}

static void km_run_sift_down(km_run_entry_t *h, size_t n, size_t i) {
  size_t c;
  km_run_entry_t tmp;
  for (;;) {
    c = 2 * i + 1;
    if (c >= n) {
      return;
    }
    if (c + 1 < n && km_run_less(&h[c + 1], &h[c])) {
      c++;
    }
    if (!km_run_less(&h[c], &h[i])) {
      return;
    }
    tmp = h[i];
    h[i] = h[c];
    h[c] = tmp;
    i = c;
  }
}

static void km_run_sift_up(km_run_entry_t *h, size_t i) {
  km_run_entry_t tmp;
  while (i > 0 && km_run_less(&h[i], &h[(i - 1) / 2])) {
    tmp = h[i];
    h[i] = h[(i - 1) / 2];
    h[(i - 1) / 2] = tmp;
    i = (i - 1) / 2;
  }
}

ds_status_t ds_optimal_merge_plan(const size_t *lengths, size_t runs,
                                  size_t ways, size_t *out_parent,
                                  size_t *out_merges, double *out_cost,
                                  ds_context_t *context) {
  ds_status_t alloc_status;
  km_run_entry_t *heap;
  km_run_entry_t top;
  size_t take;
  size_t n;
  size_t i;
  size_t j;
  size_t merges = 0;
  size_t sum;
  double cost = 0.0;
  if (out_merges == NULL || out_cost == NULL ||
      (runs > 0 && (lengths == NULL || out_parent == NULL))) {
    return DS_ERR_NULL;
  }
  if (ways < 2) {
    return DS_ERR_INVALID;
  }
  *out_merges = 0;
  *out_cost = 0.0;
  if (runs == 0) {
    return DS_OK;
  }
  if (!ds_span_fits(runs, 2 * sizeof(size_t)) ||
      !ds_span_fits(runs, sizeof(*heap))) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < 2 * runs; i++) {
    out_parent[i] = DS_TOURNAMENT_NONE;
  }
  if (runs == 1) {
    return DS_OK;
  }
  /* The first merge absorbs the implicit zero-length dummy runs. */
  take = 2 + (runs - 2) % (ways - 1);
  heap = (km_run_entry_t *)ds_request_array(
      &alloc_status, context, runs, sizeof(*heap));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  n = 0;
  for (i = 0; i < runs; i++) {
    heap[n].length = lengths[i];
    heap[n].id = i;
    n++;
  }
  for (i = n / 2; i-- > 0;) {
    km_run_sift_down(heap, n, i);
  }
  while (n > 1) {
    sum = 0;
    for (j = 0; j < take; j++) {
      top = heap[0];
      heap[0] = heap[--n];
      km_run_sift_down(heap, n, 0);
      if (top.length > KM_SIZE_MAX - sum) {
        ds_context_free(context, heap);
        return DS_ERR_OVERFLOW;
      }
      sum += top.length;
      out_parent[top.id] = runs + merges;
    }
    take = ways;
    cost += (double)sum;
    heap[n].length = sum;
    heap[n].id = runs + merges;
    km_run_sift_up(heap, n);
    n++;
    merges++;
  }
  ds_context_free(context, heap);
  *out_merges = merges;
  *out_cost = cost;
  return DS_OK;
}

/* An optimal merge may group nonadjacent runs. Carry the original
 * source through intermediate merges so ties retain their input order.
 * Only the final merge copies element payloads. */
typedef struct km_ref {
  const void *value;
  size_t source;
} km_ref_t;

typedef struct km_run {
  size_t first;
  size_t next;
  size_t length;
  size_t pos;
  km_ref_t *items;
} km_run_t;

typedef struct km_plan {
  const void *const *arrays;
  size_t *inputs;
  km_run_t *runs;
  size_t es;
  ds_compare_func_t compare;
  void *user;
  km_ref_t *refs;
  unsigned char *out;
} km_plan_t;

static int km_ref_compare(const void *a, const void *b, void *user) {
  const km_plan_t *p = (const km_plan_t *)user;
  const km_ref_t *x = (const km_ref_t *)a;
  const km_ref_t *y = (const km_ref_t *)b;
  int c = p->compare(x->value, y->value, p->user);
  return c != 0 ? c : (x->source > y->source) - (x->source < y->source);
}

static ds_status_t km_ref_next(size_t input, void *out, void *user) {
  km_plan_t *p = (km_plan_t *)user;
  size_t id = p->inputs[input];
  km_run_t *r = &p->runs[id];
  km_ref_t *ref = (km_ref_t *)out;
  if (r->pos == r->length) {
    return DS_NOT_FOUND;
  }
  if (r->items != NULL) {
    *ref = r->items[r->pos];
  } else {
    ref->source = id;
    ref->value = (const unsigned char *)p->arrays[id] + r->pos * p->es;
  }
  r->pos++;
  return DS_OK;
}

static ds_status_t km_ref_emit(const void *elem, size_t input, void *user) {
  km_plan_t *p = (km_plan_t *)user;
  const km_ref_t *ref = (const km_ref_t *)elem;
  (void)input;
  if (p->refs != NULL) {
    *p->refs++ = *ref;
  } else {
    memcpy(p->out, ref->value, p->es);
    p->out += p->es;
  }
  return DS_OK;
}

ds_status_t ds_optimal_merge_arrays(const void *const *arrays,
                                    const size_t *counts, size_t runs,
                                    size_t ways, size_t elem_size,
                                    ds_compare_func_t compare, void *user,
                                    void *out, ds_context_t *context) {
  ds_status_t alloc_status;
  km_plan_t plan;
  ds_kway_merge_config_t cfg;
  size_t *parent;
  km_run_t *r;
  size_t merges;
  size_t i;
  size_t id;
  size_t child;
  double cost;
  ds_status_t st;
  if (compare == NULL || (runs > 0 && (arrays == NULL || counts == NULL))) {
    return DS_ERR_NULL;
  }
  if (elem_size == 0 || ways < 2) {
    return DS_ERR_INVALID;
  }
  if (runs > KM_SIZE_MAX / sizeof(*r) / 2) {
    return DS_ERR_OVERFLOW;
  }
  st = km_check_arrays(arrays, counts, runs, elem_size, out);
  if (st != DS_OK || runs == 0) {
    return st;
  }
  if (runs == 1) {
    if (counts[0] != 0) {
      memmove(out, arrays[0], counts[0] * elem_size);
    }
    return DS_OK;
  }
  if (ways >= runs) {
    return ds_kway_merge_arrays(arrays, counts, runs, elem_size, compare, user,
                                DS_MERGE_LOSER_TREE, out, context);
  }
  parent = (size_t *)ds_request_array(
      &alloc_status, context, 2 * runs, sizeof(*parent));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  st = ds_optimal_merge_plan(counts, runs, ways, parent, &merges, &cost,
                             context);
  if (st != DS_OK) {
    ds_context_free(context, parent);
    return st;
  }
  r = (km_run_t *)ds_request_array(
      &alloc_status, context, runs + merges, sizeof(*r));
  if (alloc_status != DS_OK) {
    ds_context_free(context, parent);
    return alloc_status;
  }
  for (i = 0; i < runs + merges; i++) {
    r[i].length = i < runs ? counts[i] : 0;
    r[i].first = DS_TOURNAMENT_NONE;
    r[i].pos = 0;
    r[i].items = NULL;
  }
  for (i = 0; i < runs + merges - 1; i++) {
    r[i].next = r[parent[i]].first;
    r[parent[i]].first = i;
    r[parent[i]].length += r[i].length;
  }
  plan.arrays = arrays;
  plan.inputs = parent; /* reuse after building the child lists */
  plan.runs = r;
  plan.es = elem_size;
  plan.compare = compare;
  plan.user = user;
  plan.out = (unsigned char *)out;
  cfg.elem_size = sizeof(km_ref_t);
  cfg.compare = km_ref_compare;
  cfg.user = &plan;
  cfg.policy = DS_MERGE_LOSER_TREE;
  cfg.buffer = NULL;
  cfg.buffer_size = 0;
  for (id = runs; id < runs + merges; id++) {
    cfg.ways = 0;
    for (child = r[id].first; child != DS_TOURNAMENT_NONE;
         child = r[child].next) {
      plan.inputs[cfg.ways++] = child;
    }
    if (id + 1 < runs + merges && r[id].length != 0) {
      if (r[id].length > KM_SIZE_MAX / sizeof(km_ref_t)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      r[id].items = (km_ref_t *)ds_context_alloc_array(
          context, r[id].length, sizeof(km_ref_t));
      if (r[id].items == NULL) {
        st = DS_ERR_ALLOC;
        break;
      }
    }
    plan.refs = r[id].items;
    st = ds_kway_merge(&cfg, km_ref_next, km_ref_emit, NULL, context);
    if (st != DS_OK) {
      break;
    }
    for (i = 0; i < cfg.ways; i++) {
      child = plan.inputs[i];
      ds_context_free(context, r[child].items);
      r[child].items = NULL;
    }
  }
  for (i = runs; i < runs + merges; i++) {
    ds_context_free(context, r[i].items);
  }
  ds_context_free(context, r);
  ds_context_free(context, parent);
  return st;
}
