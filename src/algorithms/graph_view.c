#include "core/requests.h"
#include "core/reset.h"
#include "core/distance.h"
#include <dsa/algorithms/graph_view.h>
#include <dsa/core/checked.h>
#include <dsa/structures/indexed_heap.h>
#include <math.h>
#include <string.h>

#define G_NONE DS_GVIEW_NONE

static size_t csr_degree(const void *graph, size_t v) {
  const ds_gview_csr_t *c = (const ds_gview_csr_t *)graph;
  return c->offsets[v + 1] - c->offsets[v];
}

static void csr_edge(const void *graph, size_t v, size_t i, size_t *to,
                     double *w) {
  const ds_gview_csr_t *c = (const ds_gview_csr_t *)graph;
  size_t e = c->offsets[v] + i;
  *to = c->targets[e];
  *w = c->weights != NULL ? c->weights[e] : 1.0;
}

void ds_gview_from_csr(const ds_gview_csr_t *csr, ds_gview_t *out_view) {
  out_view->vertex_count = csr->vertex_count;
  out_view->degree = csr_degree;
  out_view->edge = csr_edge;
  out_view->graph = csr;
}

static size_t hg_view_degree(const void *graph, size_t v) {
  const ds_hypergraph_t *g = (const ds_hypergraph_t *)graph;
  size_t count = 0;
  if (v < g->vertex_count) {
    const ds_hyperedge_handle_t *edges;
    (void)ds_hypergraph_incident(g, v, &edges, &count);
  } else {
    ds_hyperedge_handle_t id;
    const size_t *members;
    if (ds_hypergraph_edge_at(g, v - g->vertex_count, &id) == DS_OK) {
      (void)ds_hypergraph_members(g, id, &members, &count);
    }
  }
  return count;
}
static void hg_view_edge(const void *graph, size_t v, size_t i, size_t *to,
                         double *weight) {
  const ds_hypergraph_t *g = (const ds_hypergraph_t *)graph;
  size_t count;
  *to = DS_GVIEW_NONE;
  *weight = 1.0;
  if (v < g->vertex_count) {
    const ds_hyperedge_handle_t *edges;
    size_t index;
    if (ds_hypergraph_incident(g, v, &edges, &count) == DS_OK && i < count &&
        ds_hypergraph_edge_index(g, edges[i], &index) == DS_OK) {
      *to = g->vertex_count + index;
    }
  } else {
    ds_hyperedge_handle_t id;
    const size_t *members;
    if (ds_hypergraph_edge_at(g, v - g->vertex_count, &id) == DS_OK &&
        ds_hypergraph_members(g, id, &members, &count) == DS_OK && i < count) {
      *to = members[i];
    }
  }
}
ds_status_t ds_gview_from_hypergraph(const ds_hypergraph_t *g,
                                     ds_gview_t *out) {
  if (g == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (ds_hypergraph_edge_count(g) > (size_t)-1 - g->vertex_count) {
    return DS_ERR_OVERFLOW;
  }
  out->vertex_count = g->vertex_count + ds_hypergraph_edge_count(g);
  out->degree = hg_view_degree;
  out->edge = hg_view_edge;
  out->graph = g;
  return DS_OK;
}

static size_t am_view_degree(const void *graph, size_t v) {
  return ds_adj_matrix_degree((const ds_adj_matrix_t *)graph, v);
}

static void am_view_edge(const void *graph, size_t v, size_t i, size_t *to,
                         double *w) {
  ds_adj_matrix_edge((const ds_adj_matrix_t *)graph, v, i, to, w);
}

void ds_gview_from_adj_matrix(const ds_adj_matrix_t *matrix,
                              ds_gview_t *out_view) {
  out_view->vertex_count = ds_adj_matrix_vertex_count(matrix);
  out_view->degree = am_view_degree;
  out_view->edge = am_view_edge;
  out_view->graph = matrix;
}

static void *g_alloc(ds_context_t *context, size_t count, size_t size) {
  if (count == 0) {
    count = 1;
  }
  if (count > ((size_t)-1) / size) {
    return NULL;
  }
  return ds_context_alloc_array(context, count, size);
}

static void g_edge(const ds_gview_t *g, size_t v, size_t i, size_t *to,
                   double *w) {
  double weight = 1.0;
  *to = G_NONE;
  g->edge(g->graph, v, i, to, &weight);
  if (w != NULL) {
    *w = weight;
  }
}

static ds_status_t g_validate(const ds_gview_t *g, bool weighted) {
  size_t width = sizeof(size_t);
  if (g->vertex_count && (g->degree == NULL || g->edge == NULL)) {
    return DS_ERR_INVALID;
  }
  if (weighted && sizeof(double) > width) {
    width = sizeof(double);
  }
  return g->vertex_count > (size_t)-1 / width ? DS_ERR_OVERFLOW : DS_OK;
}

static bool g_path_sum(double a, double b, double *out) {
  /* HUGE_VAL may be finite. Never report a reachable vertex as absent. */
  return ds_distance_add(a, b, out) && *out < HUGE_VAL;
}

ds_status_t ds_gview_bfs(const ds_gview_t *g, size_t source, size_t *out_hops,
                         size_t *out_parent, ds_context_t *context) {
  size_t *queue;
  size_t head = 0;
  size_t tail = 0;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  if (g == NULL || out_hops == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, false);
    if (check != DS_OK) {
      return check;
    }
  }
  if (source >= g->vertex_count) {
    return DS_ERR_RANGE;
  }
  queue = (size_t *)g_alloc(context, g->vertex_count, sizeof(size_t));
  if (queue == NULL) {
    return DS_ERR_ALLOC;
  }
  for (v = 0; v < g->vertex_count; v++) {
    out_hops[v] = G_NONE;
    if (out_parent != NULL) {
      out_parent[v] = G_NONE;
    }
  }
  out_hops[source] = 0;
  queue[tail++] = source;
  while (head < tail) {
    v = queue[head++];
    d = g->degree(g->graph, v);
    for (i = 0; i < d; i++) {
      g_edge(g, v, i, &to, NULL);
      if (to >= g->vertex_count) {
        ds_context_free(context, queue);
        return DS_ERR_CALLBACK;
      }
      if (out_hops[to] == G_NONE) {
        out_hops[to] = out_hops[v] + 1;
        if (out_parent != NULL) {
          out_parent[to] = v;
        }
        queue[tail++] = to;
      }
    }
  }
  ds_context_free(context, queue);
  return DS_OK;
}

static int g_compare_double(const void *a, const void *b, void *user) {
  double x = *(const double *)a;
  double y = *(const double *)b;
  (void)user;
  return (x > y) - (x < y);
}

static ds_status_t g_heap(ds_indexed_heap_t *heap, size_t n,
                          ds_context_t *context) {
  ds_indexed_heap_config_t config;
  ds_indexed_heap_config_init(&config);
  config.key_size = sizeof(double);
  config.compare = g_compare_double;
  config.context = context;
  return ds_indexed_heap_init(heap, &config, n);
}

ds_status_t ds_gview_dijkstra(const ds_gview_t *g, size_t source,
                              double *out_dist, size_t *out_parent,
                              ds_context_t *context) {
  ds_indexed_heap_t heap;
  ds_status_t status;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  double w;
  double cand;
  double dv;
  if (g == NULL || out_dist == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  if (source >= g->vertex_count) {
    return DS_ERR_RANGE;
  }
  status = g_heap(&heap, g->vertex_count, context);
  if (status != DS_OK) {
    return status;
  }
  for (v = 0; v < g->vertex_count; v++) {
    out_dist[v] = HUGE_VAL;
    if (out_parent != NULL) {
      out_parent[v] = G_NONE;
    }
  }
  out_dist[source] = 0.0;
  status = ds_indexed_heap_push(&heap, source, &out_dist[source]);
  while (status == DS_OK && !ds_indexed_heap_is_empty(&heap)) {
    status = ds_indexed_heap_pop(&heap, &v, &dv);
    if (status != DS_OK) {
      break;
    }
    d = g->degree(g->graph, v);
    for (i = 0; i < d && status == DS_OK; i++) {
      g_edge(g, v, i, &to, &w);
      if (to >= g->vertex_count) {
        status = DS_ERR_CALLBACK;
        break;
      }
      if (!(w >= 0.0 && w <= DBL_MAX)) {
        status = DS_ERR_INVALID;
        break;
      }
      if (out_dist[to] <= dv) {
        continue;
      }
      if (!g_path_sum(dv, w, &cand)) {
        status = DS_ERR_OVERFLOW;
        break;
      }
      if (cand < out_dist[to]) {
        out_dist[to] = cand;
        if (out_parent != NULL) {
          out_parent[to] = v;
        }
        status = ds_indexed_heap_push_or_update(&heap, to, &cand);
      }
    }
  }
  ds_indexed_heap_destroy(&heap);
  return status;
}

ds_status_t ds_gview_bellman_ford(const ds_gview_t *g, size_t source,
                                  double *out_dist, size_t *out_parent,
                                  bool *out_negative_cycle) {
  size_t round;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  double w;
  bool changed = true;
  if (g == NULL || out_dist == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  if (source >= g->vertex_count) {
    return DS_ERR_RANGE;
  }
  for (v = 0; v < g->vertex_count; v++) {
    out_dist[v] = HUGE_VAL;
    if (out_parent != NULL) {
      out_parent[v] = G_NONE;
    }
  }
  out_dist[source] = 0.0;
  /* n - 1 relaxation rounds; one extra round detects negative cycles. */
  for (round = 0; round < g->vertex_count && changed; round++) {
    changed = false;
    for (v = 0; v < g->vertex_count; v++) {
      if (out_dist[v] >= HUGE_VAL) {
        continue;
      }
      d = g->degree(g->graph, v);
      for (i = 0; i < d; i++) {
        double cand;
        g_edge(g, v, i, &to, &w);
        if (to >= g->vertex_count) {
          return DS_ERR_CALLBACK;
        }
        if (!ds_weight_finite(w)) {
          return DS_ERR_INVALID;
        }
        if (!g_path_sum(out_dist[v], w, &cand)) {
          return DS_ERR_OVERFLOW;
        }
        if (cand < out_dist[to]) {
          out_dist[to] = cand;
          if (out_parent != NULL) {
            out_parent[to] = v;
          }
          changed = true;
        }
      }
    }
  }
  if (out_negative_cycle != NULL) {
    *out_negative_cycle = changed && round == g->vertex_count;
  }
  return DS_OK;
}

ds_status_t ds_gview_topological_sort(const ds_gview_t *g, size_t *out_order,
                                      ds_context_t *context) {
  size_t *indegree;
  size_t n;
  size_t head = 0;
  size_t tail = 0;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  if (g == NULL || out_order == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, false);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  indegree = (size_t *)g_alloc(context, n, sizeof(size_t));
  if (indegree == NULL) {
    return DS_ERR_ALLOC;
  }
  memset(indegree, 0, (n > 0 ? n : 1) * sizeof(size_t));
  for (v = 0; v < n; v++) {
    d = g->degree(g->graph, v);
    for (i = 0; i < d; i++) {
      g_edge(g, v, i, &to, NULL);
      if (to >= n || indegree[to] == (size_t)-1) {
        ds_context_free(context, indegree);
        return to >= n ? DS_ERR_CALLBACK : DS_ERR_OVERFLOW;
      }
      indegree[to]++;
    }
  }
  /* Kahn's algorithm, using out_order itself as the queue. */
  for (v = 0; v < n; v++) {
    if (indegree[v] == 0) {
      out_order[tail++] = v;
    }
  }
  while (head < tail) {
    v = out_order[head++];
    d = g->degree(g->graph, v);
    for (i = 0; i < d; i++) {
      g_edge(g, v, i, &to, NULL);
      if (to >= n || indegree[to] == 0) {
        ds_context_free(context, indegree);
        return DS_ERR_CALLBACK;
      }
      if (--indegree[to] == 0) {
        out_order[tail++] = to;
      }
    }
  }
  ds_context_free(context, indegree);
  return tail == n ? DS_OK : DS_ERR_STATE; /* DS_ERR_STATE: a cycle */
}

ds_status_t ds_gview_scc(const ds_gview_t *g, size_t *out_component,
                         size_t *out_count, ds_context_t *context) {
  size_t n;
  size_t *index;
  size_t *low;
  size_t *stack;
  size_t *frame_v;
  size_t *frame_i;
  unsigned char *on_stack;
  size_t counter = 0;
  size_t sp = 0;
  size_t fp = 0;
  size_t components = 0;
  ds_status_t status = DS_OK;
  size_t s;
  size_t v;
  size_t w;
  size_t u;
  if (g == NULL || out_component == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, false);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  index = (size_t *)g_alloc(context, n, sizeof(size_t));
  low = (size_t *)g_alloc(context, n, sizeof(size_t));
  stack = (size_t *)g_alloc(context, n, sizeof(size_t));
  frame_v = (size_t *)g_alloc(context, n, sizeof(size_t));
  frame_i = (size_t *)g_alloc(context, n, sizeof(size_t));
  on_stack = (unsigned char *)g_alloc(context, n, 1);
  if (index == NULL || low == NULL || stack == NULL || frame_v == NULL ||
      frame_i == NULL || on_stack == NULL) {
    ds_context_free(context, index);
    ds_context_free(context, low);
    ds_context_free(context, stack);
    ds_context_free(context, frame_v);
    ds_context_free(context, frame_i);
    ds_context_free(context, on_stack);
    return DS_ERR_ALLOC;
  }
  for (v = 0; v < n; v++) {
    index[v] = G_NONE;
    on_stack[v] = 0;
  }
  /* Tarjan's algorithm with an explicit call stack (no recursion). */
  for (s = 0; s < n; s++) {
    if (index[s] != G_NONE) {
      continue;
    }
    index[s] = low[s] = counter++;
    stack[sp++] = s;
    on_stack[s] = 1;
    frame_v[fp] = s;
    frame_i[fp++] = 0;
    while (fp > 0) {
      v = frame_v[fp - 1];
      if (frame_i[fp - 1] < g->degree(g->graph, v)) {
        g_edge(g, v, frame_i[fp - 1]++, &w, NULL);
        if (w >= n) {
          status = DS_ERR_CALLBACK;
          goto scc_done;
        }
        if (index[w] == G_NONE) {
          index[w] = low[w] = counter++;
          stack[sp++] = w;
          on_stack[w] = 1;
          frame_v[fp] = w;
          frame_i[fp++] = 0;
        } else if (on_stack[w] && index[w] < low[v]) {
          low[v] = index[w];
        }
        continue;
      }
      fp--;
      if (low[v] == index[v]) {
        do {
          w = stack[--sp];
          on_stack[w] = 0;
          out_component[w] = components;
        } while (w != v);
        components++;
      }
      if (fp > 0) {
        u = frame_v[fp - 1];
        if (low[v] < low[u]) {
          low[u] = low[v];
        }
      }
    }
  }
  if (out_count != NULL) {
    *out_count = components;
  }
scc_done:
  ds_context_free(context, index);
  ds_context_free(context, low);
  ds_context_free(context, stack);
  ds_context_free(context, frame_v);
  ds_context_free(context, frame_i);
  ds_context_free(context, on_stack);
  return status;
}

ds_status_t ds_gview_bipartite(const ds_gview_t *g, unsigned char *out_side,
                               bool *out_bipartite, ds_context_t *context) {
  size_t *queue;
  size_t n;
  size_t s;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  size_t head;
  size_t tail;
  unsigned char *seen;
  bool ok = true;
  if (g == NULL || out_side == NULL || out_bipartite == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, false);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  queue = (size_t *)g_alloc(context, n, sizeof(size_t));
  seen = (unsigned char *)g_alloc(context, n, 1);
  if (queue == NULL || seen == NULL) {
    ds_context_free(context, queue);
    ds_context_free(context, seen);
    return DS_ERR_ALLOC;
  }
  memset(seen, 0, n > 0 ? n : 1);
  for (s = 0; s < n; s++) {
    if (seen[s]) {
      continue;
    }
    seen[s] = 1;
    out_side[s] = 0;
    head = 0;
    tail = 0;
    queue[tail++] = s;
    while (head < tail) {
      v = queue[head++];
      d = g->degree(g->graph, v);
      for (i = 0; i < d; i++) {
        g_edge(g, v, i, &to, NULL);
        if (to >= n) {
          ds_context_free(context, queue);
          ds_context_free(context, seen);
          return DS_ERR_CALLBACK;
        }
        if (!seen[to]) {
          seen[to] = 1;
          out_side[to] = (unsigned char)(out_side[v] ^ 1U);
          queue[tail++] = to;
        } else if (out_side[to] == out_side[v]) {
          ok = false;
        }
      }
    }
  }
  *out_bipartite = ok;
  ds_context_free(context, queue);
  ds_context_free(context, seen);
  return DS_OK;
}

ds_status_t ds_gview_prim(const ds_gview_t *g, size_t *out_parent,
                          double *out_total, ds_context_t *context) {
  ds_indexed_heap_t heap;
  ds_status_t status;
  unsigned char *done;
  double *best;
  double total = 0.0;
  double key;
  double w;
  size_t n;
  size_t s;
  size_t v;
  size_t i;
  size_t d;
  size_t to;
  if (g == NULL || out_parent == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  status = g_heap(&heap, n, context);
  if (status != DS_OK) {
    return status;
  }
  done = (unsigned char *)g_alloc(context, n, 1);
  best = (double *)g_alloc(context, n, sizeof(double));
  if (done == NULL || best == NULL) {
    ds_context_free(context, done);
    ds_context_free(context, best);
    ds_indexed_heap_destroy(&heap);
    return DS_ERR_ALLOC;
  }
  for (v = 0; v < n; v++) {
    done[v] = 0;
    best[v] = HUGE_VAL;
    out_parent[v] = G_NONE;
  }
  /* One tree per connected component (a minimum spanning forest). */
  for (s = 0; s < n && status == DS_OK; s++) {
    if (done[s]) {
      continue;
    }
    best[s] = 0.0;
    status = ds_indexed_heap_push(&heap, s, &best[s]);
    while (status == DS_OK && !ds_indexed_heap_is_empty(&heap)) {
      status = ds_indexed_heap_pop(&heap, &v, &key);
      if (status != DS_OK) {
        break;
      }
      done[v] = 1;
      if (out_total != NULL && !ds_distance_add(total, key, &total)) {
        status = DS_ERR_OVERFLOW;
        break;
      }
      d = g->degree(g->graph, v);
      for (i = 0; i < d && status == DS_OK; i++) {
        g_edge(g, v, i, &to, &w);
        if (to >= n || !ds_weight_finite(w)) {
          status = to >= n ? DS_ERR_CALLBACK : DS_ERR_INVALID;
          break;
        }
        if (!done[to] && (out_parent[to] == G_NONE || w < best[to])) {
          best[to] = w;
          out_parent[to] = v;
          status = ds_indexed_heap_push_or_update(&heap, to, &w);
        }
      }
    }
  }
  if (status == DS_OK && out_total != NULL) {
    *out_total = total;
  }
  ds_context_free(context, done);
  ds_context_free(context, best);
  ds_indexed_heap_destroy(&heap);
  return status;
}

ds_status_t ds_gview_floyd_warshall(double *dist, size_t n,
                                    size_t *out_next) {
  size_t i;
  size_t j;
  size_t k;
  double via;
  size_t cells;
  if (dist == NULL) {
    return DS_ERR_NULL;
  }
  if (!ds_size_mul(n, n, &cells) ||
      cells > (size_t)-1 / sizeof(*dist) ||
      (out_next != NULL && cells > (size_t)-1 / sizeof(*out_next))) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < cells; i++) {
    if (!ds_weight_finite(dist[i]) && !(dist[i] >= HUGE_VAL)) {
      return DS_ERR_INVALID;
    }
  }
  if (out_next != NULL) {
    for (i = 0; i < n; i++) {
      for (j = 0; j < n; j++) {
        out_next[i * n + j] =
            i == j ? i : (dist[i * n + j] < HUGE_VAL ? j : G_NONE);
      }
    }
  }
  for (k = 0; k < n; k++) {
    for (i = 0; i < n; i++) {
      if (dist[i * n + k] >= HUGE_VAL) {
        continue;
      }
      for (j = 0; j < n; j++) {
        if (dist[k * n + j] >= HUGE_VAL) {
          continue;
        }
        if (!g_path_sum(dist[i * n + k], dist[k * n + j], &via)) {
          return DS_ERR_OVERFLOW;
        }
        if (via < dist[i * n + j]) {
          dist[i * n + j] = via;
          if (out_next != NULL) {
            out_next[i * n + j] = out_next[i * n + k];
          }
        }
      }
    }
  }
  return DS_OK;
}

size_t ds_gview_path(const size_t *parent, size_t target, size_t *out_path,
                     size_t capacity) {
  size_t length = 0;
  size_t v = target;
  size_t i;
  size_t tmp;
  size_t slow = target;
  if (parent == NULL) {
    return 0;
  }
  while (v != G_NONE) {
    if (length != 0 && (length & 1U) == 0) {
      slow = parent[slow];
    }
    if (length != 0 && slow == v) {
      return 0;
    }
    if (out_path != NULL && length < capacity) {
      out_path[length] = v;
    }
    length++;
    v = parent[v];
  }
  if (out_path != NULL && length <= capacity) {
    for (i = 0; i < length / 2; i++) {
      tmp = out_path[i];
      out_path[i] = out_path[length - 1 - i];
      out_path[length - 1 - i] = tmp;
    }
  }
  return length;
}

/* ---- priority-queue algorithms with a policy ------------------------------
 */

void ds_gview_policy_init(ds_gview_policy_t *policy) {
  if (policy != NULL) {
    DS_RESET_OBJECT(ds_gview_policy_t, *policy);
  }
}

ds_status_t ds_gview_workspace_init(ds_gview_workspace_t *w, size_t vertices,
                                    ds_context_t *context) {
  if (w == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_gview_workspace_t, *w);
  w->context = context != NULL ? context : ds_default_context();
  return ds_gview_workspace_reserve(w, vertices);
}

ds_status_t ds_gview_workspace_reserve(ds_gview_workspace_t *w,
                                       size_t vertices) {
  ds_status_t alloc_status;
  size_t hb;
  size_t kb;
  void *h;
  void *s;
  void *k;
  if (w == NULL) {
    return DS_ERR_NULL;
  }
  if (vertices <= w->capacity) {
    return DS_OK;
  }
  if (!ds_size_mul(vertices, sizeof(ds_pq_handle_t), &hb) ||
      !ds_size_mul(vertices, sizeof(double), &kb)) {
    return DS_ERR_OVERFLOW;
  }
  /* Scratch is overwritten at the start of every run. Only publish
   * the new buffers once all three allocations have succeeded. */
  h = ds_request_array(&alloc_status, w->context, hb, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  s = ds_request_array(&alloc_status, w->context, vertices, 1);
  if (alloc_status != DS_OK) {
    ds_context_free(w->context, h);
    return alloc_status;
  }
  k = ds_request_array(&alloc_status, w->context, kb, 1);
  if (alloc_status != DS_OK) {
    ds_context_free(w->context, s);
    ds_context_free(w->context, h);
    return alloc_status;
  }
  ds_context_free(w->context, w->handle);
  ds_context_free(w->context, w->state);
  ds_context_free(w->context, w->key);
  w->handle = h;
  w->state = s;
  w->key = k;
  w->capacity = vertices;
  return DS_OK;
}

void ds_gview_workspace_destroy(ds_gview_workspace_t *w) {
  if (w == NULL) {
    return;
  }
  ds_context_free(w->context, w->handle);
  ds_context_free(w->context, w->state);
  ds_context_free(w->context, w->key);
  DS_RESET_OBJECT(ds_gview_workspace_t, *w);
}

typedef struct gv_item {
  double key;
  size_t vertex;
} gv_item_t;

static int gv_item_compare(const void *a, const void *b, void *user) {
  const gv_item_t *x = (const gv_item_t *)a;
  const gv_item_t *y = (const gv_item_t *)b;
  (void)user;
  if (x->key < y->key) {
    return -1;
  }
  if (x->key > y->key) {
    return 1;
  }
  return (x->vertex > y->vertex) - (x->vertex < y->vertex);
}

/* one run: the queue plus the workspace (borrowed or local) */
typedef struct gv_run {
  ds_pq_t pq;
  ds_gview_workspace_t local;
  ds_gview_workspace_t *ws;
} gv_run_t;

#define GV_UNSEEN 0
#define GV_QUEUED 1
#define GV_DONE 2

static ds_status_t gv_begin(gv_run_t *r, size_t n,
                            const ds_gview_policy_t *policy) {
  ds_gview_policy_t defaults;
  ds_status_t st;
  if (policy == NULL) {
    ds_gview_policy_init(&defaults);
    policy = &defaults;
  }
  DS_RESET_OBJECT(gv_run_t, *r);
  if (policy->workspace != NULL) {
    r->ws = policy->workspace;
    st = ds_gview_workspace_reserve(r->ws, n);
  } else {
    r->ws = &r->local;
    st = ds_gview_workspace_init(&r->local, n, policy->context);
  }
  if (st == DS_OK) {
    st = ds_pq_init(&r->pq,
                    policy->pq == NULL ? ds_pq_binary_ops() : policy->pq,
                    sizeof(gv_item_t), gv_item_compare, NULL, policy->context);
  }
  if (st != DS_OK) {
    if (r->ws == &r->local) {
      ds_gview_workspace_destroy(&r->local);
    }
    return st;
  }
  /* Avoid preallocating unreachable vertices on bounded resources. */
  if ((r->pq.context->resource & DS_RESOURCE_BOUNDED) == 0) {
    st = ds_pq_reserve(&r->pq, n);
    if (st != DS_OK) {
      ds_pq_destroy(&r->pq);
      if (r->ws == &r->local) {
        ds_gview_workspace_destroy(&r->local);
      }
      return st;
    }
  }
  if (n > 0) {
    memset(r->ws->state, GV_UNSEEN, n);
  }
  return DS_OK;
}

static void gv_end(gv_run_t *r) {
  ds_pq_destroy(&r->pq);
  if (r->ws == &r->local) {
    ds_gview_workspace_destroy(&r->local);
  }
}

/* push an unseen vertex, decrease a queued one */
static ds_status_t gv_offer(gv_run_t *r, size_t v, double key) {
  gv_item_t it;
  it.key = key;
  it.vertex = v;
  if (r->ws->state[v] == GV_QUEUED) {
    return ds_pq_update(&r->pq, r->ws->handle[v], &it);
  }
  r->ws->state[v] = GV_QUEUED;
  return ds_pq_push(&r->pq, &it, &r->ws->handle[v]);
}

static ds_status_t gv_pop(gv_run_t *r, size_t n, gv_item_t *it) {
  ds_status_t st = ds_pq_pop(&r->pq, it);
  if (st == DS_EMPTY && !ds_pq_is_empty(&r->pq)) {
    return DS_ERR_CALLBACK;
  }
  if (st == DS_OK &&
      (it->vertex >= n || r->ws->state[it->vertex] != GV_QUEUED)) {
    return DS_ERR_CALLBACK;
  }
  return st;
}

ds_status_t ds_gview_dijkstra_with(const ds_gview_t *g, size_t source,
                                   double *out_dist, size_t *out_parent,
                                   const ds_gview_policy_t *policy) {
  gv_run_t r;
  gv_item_t it;
  ds_status_t st;
  size_t n;
  size_t v;
  if (g == NULL || out_dist == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  if (source >= n) {
    return DS_ERR_RANGE;
  }
  st = gv_begin(&r, n, policy);
  if (st != DS_OK) {
    return st;
  }
  for (v = 0; v < n; v++) {
    out_dist[v] = HUGE_VAL;
    if (out_parent != NULL) {
      out_parent[v] = G_NONE;
    }
  }
  out_dist[source] = 0.0;
  st = gv_offer(&r, source, 0.0);
  while (st == DS_OK) {
    size_t u;
    size_t d;
    size_t i;
    st = gv_pop(&r, n, &it);
    if (st == DS_EMPTY) {
      st = DS_OK;
      break;
    }
    if (st != DS_OK) {
      break;
    }
    u = it.vertex;
    d = g->degree(g->graph, u);
    r.ws->state[u] = GV_DONE;
    for (i = 0; i < d && st == DS_OK; i++) {
      size_t to;
      double w;
      double cand;
      g_edge(g, u, i, &to, &w);
      if (to >= n) {
        st = DS_ERR_CALLBACK;
        break;
      }
      if (!(w >= 0.0 && w <= DBL_MAX)) {
        st = DS_ERR_INVALID; /* Dijkstra needs non-negative weights */
        break;
      }
      if (r.ws->state[to] == GV_DONE || out_dist[to] <= out_dist[u]) {
        continue;
      }
      if (!g_path_sum(out_dist[u], w, &cand)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      if (cand < out_dist[to]) {
        out_dist[to] = cand;
        if (out_parent != NULL) {
          out_parent[to] = u;
        }
        st = gv_offer(&r, to, cand);
      }
    }
  }
  gv_end(&r);
  return st;
}

ds_status_t ds_gview_prim_with(const ds_gview_t *g, size_t *out_parent,
                               double *out_total,
                               const ds_gview_policy_t *policy) {
  gv_run_t r;
  gv_item_t it;
  ds_status_t st;
  double total = 0.0;
  size_t n;
  size_t s;
  size_t v;
  if (g == NULL || out_parent == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  st = gv_begin(&r, n, policy);
  if (st != DS_OK) {
    return st;
  }
  for (v = 0; v < n; v++) {
    r.ws->key[v] = HUGE_VAL;
    out_parent[v] = G_NONE;
  }
  /* one tree per connected component (a minimum spanning forest) */
  for (s = 0; s < n && st == DS_OK; s++) {
    if (r.ws->state[s] == GV_DONE) {
      continue;
    }
    r.ws->key[s] = 0.0;
    st = gv_offer(&r, s, 0.0);
    while (st == DS_OK) {
      size_t d;
      size_t i;
      st = gv_pop(&r, n, &it);
      if (st == DS_EMPTY) {
        st = DS_OK;
        break;
      }
      if (st != DS_OK) {
        break;
      }
      v = it.vertex;
      r.ws->state[v] = GV_DONE;
      if (out_total != NULL && !ds_distance_add(total, it.key, &total)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      d = g->degree(g->graph, v);
      for (i = 0; i < d && st == DS_OK; i++) {
        size_t to;
        double w;
        g_edge(g, v, i, &to, &w);
        if (to >= n || !ds_weight_finite(w)) {
          st = to >= n ? DS_ERR_CALLBACK : DS_ERR_INVALID;
          break;
        }
        if (r.ws->state[to] == GV_UNSEEN ||
            (r.ws->state[to] == GV_QUEUED && w < r.ws->key[to])) {
          r.ws->key[to] = w;
          out_parent[to] = v;
          st = gv_offer(&r, to, w);
        }
      }
    }
  }
  if (st == DS_OK && out_total != NULL) {
    *out_total = total;
  }
  gv_end(&r);
  return st;
}

ds_status_t ds_gview_astar_with(const ds_gview_t *g, size_t source,
                                size_t target, ds_gview_heuristic_fn heuristic,
                                void *user, double *out_dist,
                                size_t *out_parent,
                                const ds_gview_policy_t *policy) {
  gv_run_t r;
  gv_item_t it;
  ds_status_t st;
  bool found = false;
  double hs;
  size_t n;
  size_t v;
  if (g == NULL || out_dist == NULL) {
    return DS_ERR_NULL;
  }
  {
    ds_status_t check = g_validate(g, true);
    if (check != DS_OK) {
      return check;
    }
  }
  n = g->vertex_count;
  if (source >= n || target >= n) {
    return DS_ERR_RANGE;
  }
  st = gv_begin(&r, n, policy);
  if (st != DS_OK) {
    return st;
  }
  for (v = 0; v < n; v++) {
    out_dist[v] = HUGE_VAL;
    if (out_parent != NULL) {
      out_parent[v] = G_NONE;
    }
  }
  out_dist[source] = 0.0;
  hs = heuristic == NULL || source == target ? 0.0 : heuristic(source, user);
  if (!ds_weight_finite(hs) && !(hs >= HUGE_VAL)) {
    st = DS_ERR_CALLBACK;
  } else if (hs < HUGE_VAL) {
    st = gv_offer(&r, source, hs);
  }
  while (st == DS_OK) {
    size_t u;
    size_t d;
    size_t i;
    st = gv_pop(&r, n, &it);
    if (st == DS_EMPTY) {
      st = DS_OK;
      break;
    }
    if (st != DS_OK) {
      break;
    }
    u = it.vertex;
    r.ws->state[u] = GV_DONE;
    if (u == target) {
      found = true; /* admissible: the first pop of the target is final */
      break;
    }
    d = g->degree(g->graph, u);
    for (i = 0; i < d && st == DS_OK; i++) {
      size_t to;
      double w;
      double cand;
      double h;
      g_edge(g, u, i, &to, &w);
      if (to >= n) {
        st = DS_ERR_CALLBACK;
        break;
      }
      if (!(w >= 0.0 && w <= DBL_MAX)) {
        st = DS_ERR_INVALID;
        break;
      }
      if (!g_path_sum(out_dist[u], w, &cand)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      if (!(cand < out_dist[to])) {
        continue;
      }
      h = heuristic == NULL || to == target ? 0.0 : heuristic(to, user);
      out_dist[to] = cand;
      if (out_parent != NULL) {
        out_parent[to] = u;
      }
      if (!ds_weight_finite(h) && !(h >= HUGE_VAL)) {
        st = DS_ERR_CALLBACK;
        break;
      }
      if (h >= HUGE_VAL) {
        continue; /* the target is unreachable from there */
      }
      if (r.ws->state[to] == GV_DONE) {
        r.ws->state[to] = GV_UNSEEN; /* reopened by an inconsistent h */
      }
      if (!ds_distance_add(cand, h, &cand)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      st = gv_offer(&r, to, cand);
    }
  }
  gv_end(&r);
  if (st != DS_OK) {
    return st;
  }
  return found ? DS_OK : DS_NOT_FOUND;
}
