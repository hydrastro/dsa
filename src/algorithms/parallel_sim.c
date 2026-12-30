#include "core/requests.h"
#include "core/reset.h"
#include <dsa/core/checked.h>
#include <dsa/algorithms/parallel_sim.h>
#include <dsa/core/boolean.h>
#include <string.h>

#define PR_NONE DS_PRAM_NONE

static size_t pr_log_bound(size_t n) {
  size_t r = 2;
  while (n > 1) {
    n = n / 2 + n % 2;
    ++r;
  }
  return r;
}

/* Follow each link at most twice. Reuse workspace before the first
 * round. A cycle whose length is a power of two can otherwise become
 * indistinguishable from self-rooted trees after pointer doubling. */
static ds_status_t pr_validate(const size_t *next, size_t n, bool roots,
                               unsigned char *state) {
  size_t i;
  memset(state, 0, n);
  for (i = 0; i < n; ++i) {
    size_t v = i;
    while (v != PR_NONE) {
      if (v >= n || state[v] == 1) {
        return DS_ERR_INVALID;
      }
      if (state[v] == 2 || (roots && next[v] == v)) {
        break;
      }
      state[v] = 1;
      v = next[v];
    }
    v = i;
    while (v != PR_NONE && state[v] == 1) {
      state[v] = 2;
      v = next[v];
    }
  }
  return DS_OK;
}

static ds_status_t pr_empty(size_t *out_rounds) {
  if (out_rounds != NULL) {
    *out_rounds = 0;
  }
  return DS_OK;
}

/* a coin per (seed, round, node): the same whatever runs which task */
static unsigned pr_coin(unsigned long seed, size_t round, size_t v) {
  unsigned long x = (seed ^ ((unsigned long)round * 0x9E3779B9UL) ^
                     ((unsigned long)v * 0x85EBCA6BUL)) &
                    0xFFFFFFFFUL;
  x ^= x >> 16;
  x = (x * 0x7FEB352DUL) & 0xFFFFFFFFUL;
  x ^= x >> 15;
  x = (x * 0x846CA68BUL) & 0xFFFFFFFFUL;
  x ^= x >> 16;
  return (unsigned)(x & 1UL);
}

static bool pr_any(const unsigned char *flag, size_t tasks) {
  size_t t;
  for (t = 0; t < tasks; t++) {
    if (flag[t]) {
      return true;
    }
  }
  return false;
}

/* ---- pointer jumping and shortcutting ---- */

typedef struct pr_jump {
  size_t n;
  size_t tasks;
  const size_t *next;
  size_t *nx[2];
  size_t *rk[2]; /* ranks, or roots */
  unsigned char *flag;
  int cur;
  int init;
} pr_jump_t;

static void pr_rank_task(size_t t, void *arg) {
  pr_jump_t *j = (pr_jump_t *)arg;
  size_t lo;
  size_t hi;
  size_t i;
  unsigned char any = 0;
  ds_executor_chunk(j->n, j->tasks, t, &lo, &hi);
  if (j->init) {
    for (i = lo; i < hi; i++) {
      j->nx[0][i] = j->next[i];
      j->rk[0][i] = j->next[i] == PR_NONE ? 0 : 1;
    }
    return;
  }
  {
    const size_t *nx = j->nx[j->cur];
    const size_t *rk = j->rk[j->cur];
    size_t *nx2 = j->nx[1 - j->cur];
    size_t *rk2 = j->rk[1 - j->cur];
    for (i = lo; i < hi; i++) {
      if (nx[i] != PR_NONE) {
        rk2[i] = rk[i] + rk[nx[i]];
        nx2[i] = nx[nx[i]];
        any |= (unsigned char)(nx2[i] != PR_NONE);
      } else {
        rk2[i] = rk[i];
        nx2[i] = PR_NONE;
      }
    }
  }
  j->flag[t] = any;
}

static void pr_roots_task(size_t t, void *arg);

/* Pack the per-task flags into the final size_t slots. */
static ds_status_t pr_jump_layout(size_t n, size_t tasks, bool roots,
                                  size_t *out_count) {
  size_t flags, words;
  if (out_count == NULL) {
    return DS_ERR_NULL;
  }
  flags = n == 0 ? 0 : (tasks - 1) / sizeof(size_t) + 1;
  if (!ds_size_mul_add(n, roots ? 2 : 4, flags, &words) ||
      words > (size_t)-1 / sizeof(size_t)) {
    return DS_ERR_OVERFLOW;
  }
  *out_count = words;
  return DS_OK;
}

static ds_status_t pr_jump_run(const ds_executor_t *executor,
                               const size_t *next, size_t n, size_t *out,
                               size_t *out_rounds, ds_context_t *context,
                               bool roots, bool allocate, size_t *buf,
                               size_t capacity) {
  ds_status_t alloc_status;
  ds_task_fn task = roots ? pr_roots_task : pr_rank_task;
  ds_executor_t ex;
  pr_jump_t j;
  size_t rounds = 0;
  size_t words;
  ds_status_t st;
  if (n == 0) {
    return pr_empty(out_rounds);
  }
  if (next == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  ex = executor != NULL ? *executor : *ds_executor_sequential();
  j.n = n;
  j.tasks = ds_executor_tasks(&ex, n);
  st = pr_jump_layout(n, j.tasks, roots, &words);
  if (st != DS_OK) {
    return st;
  }
  if (allocate) {
    buf = (size_t *)ds_request_array(
        &alloc_status, context, words, sizeof(size_t));
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
  } else if (capacity < words) {
    return DS_ERR_RANGE;
  } else if (buf == NULL) {
    return DS_ERR_NULL;
  }
  st = pr_validate(next, n, roots, (unsigned char *)buf);
  j.flag = (unsigned char *)(buf + (roots ? 2 : 4) * n);
  j.next = next;
  j.rk[0] = buf;
  j.rk[1] = buf + n;
  j.nx[0] = roots ? NULL : buf + 2 * n;
  j.nx[1] = roots ? NULL : buf + 3 * n;
  j.cur = 0;
  j.init = 1;
  if (st == DS_OK) {
    st = ds_executor_run(&ex, j.tasks, task, &j);
  }
  j.init = 0;
  while (st == DS_OK) {
    st = ds_executor_run(&ex, j.tasks, task, &j);
    if (st != DS_OK) {
      break;
    }
    j.cur = 1 - j.cur;
    if (!pr_any(j.flag, j.tasks)) {
      if (!roots) {
        ++rounds;
      }
      memcpy(out, j.rk[j.cur], n * sizeof(size_t));
      if (out_rounds != NULL) {
        *out_rounds = rounds;
      }
      break;
    }
    ++rounds;
  }
  if (allocate) {
    ds_context_free(context, buf);
  }
  return st;
}

ds_status_t ds_pram_list_rank_workspace_size(
    const ds_executor_t *ex, size_t n, size_t *out_count) {
  return pr_jump_layout(n, ds_executor_tasks(ex, n), false, out_count);
}

ds_status_t ds_pram_list_rank_with_workspace(
    const ds_executor_t *ex, const size_t *next, size_t n, size_t *rank,
    size_t *out_rounds, size_t *workspace, size_t capacity) {
  return pr_jump_run(ex, next, n, rank, out_rounds, NULL, false, false,
                     workspace, capacity);
}

ds_status_t ds_pram_find_roots_workspace_size(
    const ds_executor_t *ex, size_t n, size_t *out_count) {
  return pr_jump_layout(n, ds_executor_tasks(ex, n), true, out_count);
}

ds_status_t ds_pram_find_roots_with_workspace(
    const ds_executor_t *ex, const size_t *parent, size_t n, size_t *root,
    size_t *out_rounds, size_t *workspace, size_t capacity) {
  return pr_jump_run(ex, parent, n, root, out_rounds, NULL, true, false,
                     workspace, capacity);
}

ds_status_t ds_pram_list_rank_on(const ds_executor_t *ex, const size_t *next,
                                 size_t n, size_t *rank, size_t *out_rounds,
                                 ds_context_t *context) {
  return pr_jump_run(ex, next, n, rank, out_rounds, context, false, true,
                     NULL, 0);
}

ds_status_t ds_pram_list_rank(const size_t *next, size_t n, size_t *rank,
                              size_t *out_rounds, ds_context_t *context) {
  return ds_pram_list_rank_on(NULL, next, n, rank, out_rounds, context);
}

typedef struct pr_scan {
  size_t n;
  size_t tasks;
  size_t es;
  ds_pram_op_func_t op;
  void *user;
  size_t *nx[2];
  unsigned char *v[2];
  unsigned char *flag;
  int cur;
} pr_scan_t;

static void pr_scan_task(size_t t, void *arg) {
  pr_scan_t *j = (pr_scan_t *)arg;
  const size_t *nx = j->nx[j->cur];
  const unsigned char *v = j->v[j->cur];
  size_t *nx2 = j->nx[1 - j->cur];
  unsigned char *v2 = j->v[1 - j->cur];
  size_t lo;
  size_t hi;
  size_t i;
  unsigned char any = 0;
  ds_executor_chunk(j->n, j->tasks, t, &lo, &hi);
  for (i = lo; i < hi; i++) {
    if (nx[i] != PR_NONE) {
      j->op(v + i * j->es, v + nx[i] * j->es, v2 + i * j->es, j->user);
      nx2[i] = nx[nx[i]];
      any |= (unsigned char)(nx2[i] != PR_NONE);
    } else {
      memcpy(v2 + i * j->es, v + i * j->es, j->es);
      nx2[i] = PR_NONE;
    }
  }
  j->flag[t] = any;
}

ds_status_t ds_pram_list_scan_on(const ds_executor_t *ex, const size_t *next,
                                 size_t n, const void *values,
                                 size_t elem_size, ds_pram_op_func_t op,
                                 void *user, void *out, size_t *out_rounds,
                                 ds_context_t *context) {
  ds_status_t alloc_status;
  pr_scan_t j;
  ds_executor_t schedule;
  size_t *nbuf;
  unsigned char *vbuf;
  size_t rounds = 0, indices, bytes;
  ds_status_t st;
  if (elem_size == 0) {
    return DS_ERR_INVALID;
  }
  if (n == 0) {
    return pr_empty(out_rounds);
  }
  if (next == NULL || values == NULL || out == NULL || op == NULL) {
    return DS_ERR_NULL;
  }
  schedule = ex != NULL ? *ex : *ds_executor_sequential();
  j.n = n;
  j.tasks = ds_executor_tasks(&schedule, n);
  if (!ds_size_mul(n, 2, &indices) ||
      !ds_size_mul_add(indices, sizeof(size_t), j.tasks, &indices) ||
      !ds_size_mul(n, elem_size, &bytes) || bytes > (size_t)-1 / 2) {
    return DS_ERR_OVERFLOW;
  }
  nbuf = (size_t *)ds_request_array(&alloc_status, context, indices, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  st = pr_validate(next, n, false, (unsigned char *)nbuf);
  if (st != DS_OK) {
    ds_context_free(context, nbuf);
    return st;
  }
  vbuf = (unsigned char *)ds_request_array(
      &alloc_status, context, 2 * bytes, 1);
  if (alloc_status != DS_OK) {
    ds_context_free(context, nbuf);
    return alloc_status;
  }
  j.flag = (unsigned char *)nbuf + (indices - j.tasks);
  j.es = elem_size;
  j.op = op;
  j.user = user;
  j.nx[0] = nbuf;
  j.nx[1] = nbuf + n;
  j.v[0] = vbuf;
  j.v[1] = vbuf + bytes;
  j.cur = 0;
  memcpy(j.nx[0], next, n * sizeof(size_t));
  memcpy(vbuf, values, bytes);
  for (;;) {
    st = ds_executor_run(&schedule, j.tasks, pr_scan_task, &j);
    if (st != DS_OK) {
      break;
    }
    j.cur = 1 - j.cur;
    rounds++;
    if (!pr_any(j.flag, j.tasks)) {
      memcpy(out, j.v[j.cur], bytes);
      if (out_rounds != NULL) {
        *out_rounds = rounds;
      }
      break;
    }
  }
  ds_context_free(context, nbuf);
  ds_context_free(context, vbuf);
  return st;
}

ds_status_t ds_pram_list_scan(const size_t *next, size_t n, const void *values,
                              size_t elem_size, ds_pram_op_func_t op,
                              void *user, void *out, size_t *out_rounds,
                              ds_context_t *context) {
  return ds_pram_list_scan_on(NULL, next, n, values, elem_size, op, user, out,
                              out_rounds, context);
}

static void pr_roots_task(size_t t, void *arg) {
  pr_jump_t *j = (pr_jump_t *)arg;
  size_t lo;
  size_t hi;
  size_t i;
  unsigned char changed = 0;
  ds_executor_chunk(j->n, j->tasks, t, &lo, &hi);
  if (j->init) {
    for (i = lo; i < hi; i++) {
      j->rk[0][i] = j->next[i] == PR_NONE ? i : j->next[i];
    }
    return;
  }
  {
    const size_t *r = j->rk[j->cur];
    size_t *r2 = j->rk[1 - j->cur];
    for (i = lo; i < hi; i++) {
      r2[i] = r[r[i]];
      changed |= (unsigned char)(r2[i] != r[i]);
    }
  }
  j->flag[t] = changed;
}

ds_status_t ds_pram_find_roots_on(const ds_executor_t *ex,
                                  const size_t *parent, size_t n, size_t *root,
                                  size_t *out_rounds, ds_context_t *context) {
  return pr_jump_run(ex, parent, n, root, out_rounds, context, true, true,
                     NULL, 0);
}

ds_status_t ds_pram_find_roots(const size_t *parent, size_t n, size_t *root,
                               size_t *out_rounds, ds_context_t *context) {
  return ds_pram_find_roots_on(NULL, parent, n, root, out_rounds, context);
}

/* ---- list contraction ---- */

typedef struct pr_contract {
  size_t tasks;
  unsigned long seed;
  size_t round;
  size_t *succ;
  size_t *pred;
  size_t *w;
  size_t *osucc; /* when spliced: the successor then */
  size_t *ow;    /* and the distance to it */
  size_t *cand;  /* the interior nodes still in a list */
  size_t ncand;
  size_t *cand2;
  size_t *removed; /* every spliced node, round after round */
  size_t nremoved;
  size_t *sel_at; /* per task: where its selected and kept nodes go */
  size_t *keep_at;
  size_t *rank;
  size_t from; /* the nodes of one round: removed[from .. to) */
  size_t to;
  int phase;
} pr_contract_t;

static bool pr_selected(const pr_contract_t *j, size_t v) {
  return pr_coin(j->seed, j->round, v) &&
         !pr_coin(j->seed, j->round, j->pred[v]);
}

static void pr_contract_task(size_t t, void *arg) {
  pr_contract_t *j = (pr_contract_t *)arg;
  size_t lo;
  size_t hi;
  size_t i;
  if (j->phase >= 2) {
    ds_executor_chunk(j->to - j->from, j->tasks, t, &lo, &hi);
    for (i = lo; i < hi; i++) {
      size_t v = j->removed[j->from + i];
      if (j->phase == 2) { /* splice: the selected are independent, so no
                            * two touch the same node */
        size_t p = j->pred[v];
        size_t s = j->succ[v];
        j->osucc[v] = s;
        j->ow[v] = j->w[v];
        j->succ[p] = s;
        j->w[p] += j->w[v];
        j->pred[s] = p;
      } else { /* expansion */
        j->rank[v] = j->rank[j->osucc[v]] + j->ow[v];
      }
    }
    return;
  }
  ds_executor_chunk(j->ncand, j->tasks, t, &lo, &hi);
  if (j->phase == 0) { /* count the selected and the kept */
    size_t sel = 0;
    for (i = lo; i < hi; i++) {
      sel += pr_selected(j, j->cand[i]);
    }
    j->sel_at[t] = sel;
    j->keep_at[t] = (hi - lo) - sel;
  } else { /* move them to their places */
    size_t at = j->sel_at[t];
    size_t keep = j->keep_at[t];
    for (i = lo; i < hi; i++) {
      size_t v = j->cand[i];
      if (pr_selected(j, v)) {
        j->removed[at++] = v;
      } else {
        j->cand2[keep++] = v;
      }
    }
  }
}

ds_status_t ds_pram_list_contract_rank_on(const ds_executor_t *ex,
                                          const size_t *next, size_t n,
                                          size_t *rank, unsigned long seed,
                                          size_t *out_rounds,
                                          ds_context_t *context) {
  ds_status_t alloc_status;
  pr_contract_t j;
  ds_executor_t schedule;
  size_t *buf;
  size_t *offsets;
  size_t *round_at;
  size_t i, bytes, words;
  size_t rounds = 0;
  size_t limit;
  size_t tasks_max;
  ds_status_t st;
  if (n == 0) {
    return pr_empty(out_rounds);
  }
  if (next == NULL || rank == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(pr_contract_t, j);
  schedule = ex != NULL ? *ex : *ds_executor_sequential();
  tasks_max = ds_executor_tasks(&schedule, n);
  if (!ds_size_mul_add(pr_log_bound(n), 64, 64, &limit) ||
      !ds_size_mul_add(tasks_max, 2, limit, &words) ||
      !ds_size_mul_add(n, 8, words, &words) ||
      !ds_size_mul(words, sizeof(size_t), &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  buf = (size_t *)ds_request_array(&alloc_status, context, bytes, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  st = pr_validate(next, n, false, (unsigned char *)buf);
  if (st != DS_OK) {
    ds_context_free(context, buf);
    return st;
  }
  offsets = buf + 8 * n;
  j.seed = seed == 0 ? 2463534242UL : seed;
  j.succ = buf;
  j.pred = buf + n;
  j.w = buf + 2 * n;
  j.osucc = buf + 3 * n;
  j.ow = buf + 4 * n;
  j.cand = buf + 5 * n;
  j.cand2 = buf + 6 * n;
  j.removed = buf + 7 * n;
  j.sel_at = offsets;
  j.keep_at = offsets + tasks_max;
  round_at = offsets + 2 * tasks_max;
  /* The predecessor table is dead by the time expansion starts. */
  j.rank = j.pred;
  for (i = 0; i < n; i++) {
    j.pred[i] = PR_NONE;
  }
  for (i = 0; i < n && st == DS_OK; i++) {
    j.succ[i] = next[i];
    j.w[i] = next[i] == PR_NONE ? 0 : 1;
    if (next[i] != PR_NONE) {
      if (j.pred[next[i]] != PR_NONE) {
        st = DS_ERR_INVALID; /* two predecessors */
      }
      j.pred[next[i]] = i;
    }
  }
  for (i = 0; i < n && st == DS_OK; i++) {
    if (j.pred[i] != PR_NONE && j.succ[i] != PR_NONE) {
      j.cand[j.ncand++] = i;
    }
  }
  /* contraction: each round splices the interior nodes that flipped heads
   * while their predecessor flipped tails */
  while (st == DS_OK && j.ncand > 0) {
    size_t t;
    size_t sel = 0;
    size_t keep = 0;
    size_t *tmp;
    if (rounds == limit) {
      /* A valid list can have unlucky deterministic coin flips. Finish
       * in linear work rather than treating an exhausted budget as a
       * malformed list. The predecessor table doubles as staged output. */
      for (i = 0; i < n; ++i) {
        j.pred[i] = PR_NONE;
      }
      for (i = 0; i < n; ++i) {
        if (next[i] != PR_NONE) {
          j.pred[next[i]] = i;
        }
      }
      for (i = 0; i < n; ++i) {
        if (next[i] == PR_NONE) {
          size_t v = i;
          size_t distance = 0;
          while (v != PR_NONE) {
            size_t previous = j.pred[v];
            j.rank[v] = distance++;
            v = previous;
          }
        }
      }
      goto contract_done;
    }
    j.round = ++rounds;
    j.tasks = ds_executor_tasks(&schedule, j.ncand);
    j.phase = 0;
    st = ds_executor_run(&schedule, j.tasks, pr_contract_task, &j);
    if (st != DS_OK) {
      goto contract_done;
    }
    for (t = 0; t < j.tasks; t++) { /* prefix sums: where each task writes */
      size_t s2 = j.sel_at[t];
      size_t k2 = j.keep_at[t];
      j.sel_at[t] = j.nremoved + sel;
      j.keep_at[t] = keep;
      sel += s2;
      keep += k2;
    }
    j.phase = 1;
    st = ds_executor_run(&schedule, j.tasks, pr_contract_task, &j);
    if (st != DS_OK) {
      goto contract_done;
    }
    round_at[rounds - 1] = j.nremoved;
    j.from = j.nremoved;
    j.to = j.nremoved + sel;
    if (sel > 0) {
      j.tasks = ds_executor_tasks(&schedule, sel);
      j.phase = 2;
      st = ds_executor_run(&schedule, j.tasks, pr_contract_task, &j);
      if (st != DS_OK) {
        goto contract_done;
      }
    }
    j.nremoved += sel;
    tmp = j.cand;
    j.cand = j.cand2;
    j.cand2 = tmp;
    j.ncand = keep;
  }
  if (st == DS_OK) {
    size_t r;
    /* survivors: tails rank 0, a head ranks its distance to its tail */
    for (i = 0; i < n; i++) {
      j.rank[i] = j.succ[i] == PR_NONE ? 0 : j.w[i];
    }
    /* expansion, round by round in reverse */
    j.phase = 3;
    for (r = rounds; r-- > 0;) {
      j.from = round_at[r];
      j.to = r + 1 < rounds ? round_at[r + 1] : j.nremoved;
      if (j.to > j.from) {
        j.tasks = ds_executor_tasks(&schedule, j.to - j.from);
        st = ds_executor_run(&schedule, j.tasks, pr_contract_task, &j);
        if (st != DS_OK) {
          goto contract_done;
        }
      }
    }
  }
contract_done:
  if (st == DS_OK) {
    memcpy(rank, j.rank, n * sizeof(size_t));
    if (out_rounds != NULL) {
      *out_rounds = rounds;
    }
  }
  ds_context_free(context, buf);
  return st;
}

ds_status_t ds_pram_list_contract_rank(const size_t *next, size_t n,
                                       size_t *rank, unsigned long seed,
                                       size_t *out_rounds,
                                       ds_context_t *context) {
  return ds_pram_list_contract_rank_on(NULL, next, n, rank, seed, out_rounds,
                                       context);
}

/* ---- tree contraction ---- */

typedef struct pr_tree {
  size_t tasks;
  const ds_pram_expr_op_t *op;
  const double *value;
  size_t *l;
  size_t *r;
  size_t *par;
  size_t *leaves;
  size_t nl;
  size_t *leaves2;
  size_t *count;             /* per task */
  unsigned char *left_child; /* v is its parent's left child */
  double *fa;
  double *fb;
  size_t root;
  int phase; /* 0, 1: rakes; 2: count survivors; 3: compact them */
} pr_tree_t;

/* rakes the odd-numbered leaves (indices 0, 2, ...) that are left (phase
 * 0) or right (phase 1) children: no two of them touch the same nodes */
static void pr_tree_task(size_t t, void *arg) {
  pr_tree_t *j = (pr_tree_t *)arg;
  size_t lo;
  size_t hi;
  size_t i;
  if (j->phase >= 2) {
    ds_executor_chunk(j->nl, j->tasks, t, &lo, &hi);
    if (j->phase == 2) {
      size_t c = 0;
      for (i = lo; i < hi; i++) {
        c += j->leaves[i] != PR_NONE;
      }
      j->count[t] = c;
    } else {
      size_t at = j->count[t];
      for (i = lo; i < hi; i++) {
        if (j->leaves[i] != PR_NONE) {
          j->leaves2[at++] = j->leaves[i];
        }
      }
    }
    return;
  }
  ds_executor_chunk((j->nl + 1) / 2, j->tasks, t, &lo, &hi);
  for (i = lo; i < hi; i++) {
    size_t k = 2 * i;
    size_t u = j->leaves[k];
    size_t p;
    size_t s;
    size_t g;
    double c;
    double ga;
    double gb;
    if (u == PR_NONE) {
      continue;
    }
    p = j->par[u];
    /* the side is u's own flag: reading l[p] instead would race with a
     * rake below p's other child rewriting it */
    if (p == PR_NONE || (j->phase == 0) != (j->left_child[u] != 0)) {
      continue;
    }
    s = j->left_child[u] ? j->r[p] : j->l[p];
    c = j->fa[u] * j->value[u] + j->fb[u];
    if (j->op[p] == DS_PRAM_ADD) {
      ga = j->fa[s];
      gb = j->fb[s] + c;
    } else {
      ga = c * j->fa[s];
      gb = c * j->fb[s];
    }
    /* s takes p's place with label f_p o g */
    j->fb[s] = j->fa[p] * gb + j->fb[p];
    j->fa[s] = j->fa[p] * ga;
    g = j->par[p];
    j->par[s] = g;
    j->left_child[s] = j->left_child[p];
    if (g != PR_NONE) {
      if (j->left_child[p]) {
        j->l[g] = s;
      } else {
        j->r[g] = s;
      }
    } else {
      j->root = s; /* only the rake at the root writes it */
    }
    j->par[u] = PR_NONE;
    j->leaves[k] = PR_NONE; /* raked */
  }
}

ds_status_t ds_pram_expr_eval_on(const ds_executor_t *ex, const size_t *left,
                                 const size_t *right,
                                 const ds_pram_expr_op_t *op,
                                 const double *value, size_t n, size_t root,
                                 double *out_value, size_t *out_rounds,
                                 ds_context_t *context) {
  ds_status_t alloc_status;
  pr_tree_t j;
  ds_executor_t schedule;
  ds_status_t st = DS_OK;
  size_t bytes, values, visited = 0;
  size_t *stack;
  size_t *buf;
  size_t top = 0;
  size_t i;
  size_t rounds = 0;
  size_t v;
  size_t tasks_max;
  if (n == 0 || left == NULL || right == NULL || op == NULL || value == NULL ||
      out_value == NULL) {
    return n == 0 ? DS_ERR_INVALID : DS_ERR_NULL;
  }
  if (root >= n) {
    return DS_ERR_RANGE;
  }
  schedule = ex != NULL ? *ex : *ds_executor_sequential();
  tasks_max = ds_executor_tasks(&schedule, n);
  if (!ds_size_mul_add(n, 6, tasks_max, &bytes) ||
      !ds_size_mul_add(bytes, sizeof(size_t), n, &bytes) ||
      !ds_size_mul(n, 2, &values) ||
      !ds_size_mul(values, sizeof(double), &values) ||
      n > (size_t)-1 / sizeof(*op)) {
    return DS_ERR_OVERFLOW;
  }
  if (n % 2 == 0) {
    return DS_ERR_INVALID;
  }
  for (i = 0; i < n; i++) {
    if (op[i] == DS_PRAM_LEAF) {
      if (left[i] != PR_NONE || right[i] != PR_NONE) {
        return DS_ERR_INVALID;
      }
    } else if ((op[i] != DS_PRAM_ADD && op[i] != DS_PRAM_MUL) ||
               left[i] >= n || right[i] >= n || left[i] == right[i]) {
      return DS_ERR_INVALID;
    }
  }
  DS_RESET_OBJECT(pr_tree_t, j);
  buf = (size_t *)ds_request_array(&alloc_status, context, bytes, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  j.left_child = (unsigned char *)buf + (bytes - n);
  memset(j.left_child, 0, n);
  j.fa = (double *)ds_request_array(&alloc_status, context, values, 1);
  if (alloc_status != DS_OK) {
    ds_context_free(context, buf);
    return alloc_status;
  }
  j.l = buf;
  j.r = buf + n;
  j.par = buf + 2 * n;
  j.leaves = buf + 3 * n;
  j.leaves2 = buf + 4 * n;
  stack = buf + 5 * n;
  j.count = buf + 6 * n;
  j.fb = j.fa + n;
  j.op = op;
  j.value = value;
  j.root = root;
  for (i = 0; i < n; i++) {
    j.l[i] = left[i];
    j.r[i] = right[i];
    j.par[i] = PR_NONE;
    j.fa[i] = 1.0;
    j.fb[i] = 0.0;
  }
  /* leaves left to right (and parent links), checking it is a tree */
  stack[top++] = root;
  while (top > 0) {
    v = stack[--top];
    ++visited;
    if (op[v] == DS_PRAM_LEAF) {
      j.leaves[j.nl++] = v;
      continue;
    }
    if (j.par[j.l[v]] != PR_NONE || j.par[j.r[v]] != PR_NONE ||
        j.l[v] == root || j.r[v] == root || top + 2 > n) {
      st = DS_ERR_INVALID;
      goto tree_done;
    }
    j.par[j.l[v]] = v;
    j.par[j.r[v]] = v;
    j.left_child[j.l[v]] = 1;
    stack[top++] = j.r[v];
    stack[top++] = j.l[v];
  }
  if (visited != n) {
    st = DS_ERR_INVALID;
    goto tree_done;
  }
  /* rake rounds: odd-numbered left leaves, then odd-numbered right leaves,
   * then the survivors compacted in order */
  while (j.nl > 1) {
    size_t t;
    size_t sum = 0;
    size_t *tmp;
    j.tasks = ds_executor_tasks(&schedule, (j.nl + 1) / 2);
    j.phase = 0;
    st = ds_executor_run(&schedule, j.tasks, pr_tree_task, &j);
    if (st != DS_OK) {
      goto tree_done;
    }
    j.phase = 1;
    st = ds_executor_run(&schedule, j.tasks, pr_tree_task, &j);
    if (st != DS_OK) {
      goto tree_done;
    }
    j.tasks = ds_executor_tasks(&schedule, j.nl);
    j.phase = 2;
    st = ds_executor_run(&schedule, j.tasks, pr_tree_task, &j);
    if (st != DS_OK) {
      goto tree_done;
    }
    for (t = 0; t < j.tasks; t++) {
      size_t c = j.count[t];
      j.count[t] = sum;
      sum += c;
    }
    j.phase = 3;
    st = ds_executor_run(&schedule, j.tasks, pr_tree_task, &j);
    if (st != DS_OK) {
      goto tree_done;
    }
    tmp = j.leaves;
    j.leaves = j.leaves2;
    j.leaves2 = tmp;
    j.nl = sum;
    rounds++;
  }
  *out_value = j.fa[j.root] * value[j.root] + j.fb[j.root];
  if (out_rounds != NULL) {
    *out_rounds = rounds;
  }
tree_done:
  ds_context_free(context, buf);
  ds_context_free(context, j.fa);
  return st;
}

ds_status_t ds_pram_expr_eval(const size_t *left, const size_t *right,
                              const ds_pram_expr_op_t *op, const double *value,
                              size_t n, size_t root, double *out_value,
                              size_t *out_rounds, ds_context_t *context) {
  return ds_pram_expr_eval_on(NULL, left, right, op, value, n, root, out_value,
                              out_rounds, context);
}
