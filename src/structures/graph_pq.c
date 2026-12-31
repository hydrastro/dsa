/* Keep the pluggable heap adapter in its own archive member. */
#include "core/requests.h"
#include "structures/graph_paths.h"

typedef struct graph_pq_item {
  double distance;
  size_t vertex;
} graph_pq_item_t;

static int graph_pq_compare(const void *a, const void *b, void *user) {
  const graph_pq_item_t *x = (const graph_pq_item_t *)a;
  const graph_pq_item_t *y = (const graph_pq_item_t *)b;
  (void)user;
  if (x->distance < y->distance) {
    return -1;
  }
  if (x->distance > y->distance) {
    return 1;
  }
  return (x->vertex > y->vertex) - (x->vertex < y->vertex);
}

ds_status_t ds_graph_dijkstra_pq(ds_graph_t *graph, size_t start,
                                 double *out_distances, size_t *out_previous,
                                 size_t capacity, const ds_pq_ops_t *ops) {
  ds_pq_t pq;
  ds_pq_handle_t *handle;
  unsigned char *state;
  graph_pq_item_t item;
  ds_status_t st;
  size_t i, j;
  st = graph_dijkstra_inputs(graph, start, out_distances, out_previous,
                             capacity);
  if (st != DS_OK) {
    return st;
  }
  /* A handle is read only while its vertex is pending. */
  handle = (ds_pq_handle_t *)ds_request_array(
      &st, graph->context, graph->vertex_count, sizeof(*handle));
  if (st != DS_OK) {
    return st;
  }
  state = (unsigned char *)ds_request_zeroed(
      &st, graph->context, graph->vertex_count, sizeof(*state));
  if (st != DS_OK) {
    ds_context_free(graph->context, handle);
    return st;
  }
  st = ds_pq_init(&pq, ops, sizeof(graph_pq_item_t), graph_pq_compare, NULL,
                  graph->context);
  if (st != DS_OK) {
    ds_context_free(graph->context, handle);
    ds_context_free(graph->context, state);
    return st;
  }
  for (i = 0U; i < graph->vertex_count; i++) {
    out_distances[i] = DBL_MAX;
    out_previous[i] = (size_t)-1;
  }
  out_distances[start] = 0.0;
  item.distance = 0.0;
  item.vertex = start;
  st = ds_pq_push(&pq, &item, &handle[start]);
  if (st == DS_OK) {
    state[start] = GRAPH_PENDING;
  }
  while (st == DS_OK) {
    size_t u;
    st = ds_pq_pop(&pq, &item);
    if (st == DS_EMPTY) {
      st = ds_pq_is_empty(&pq) ? DS_OK : DS_ERR_CALLBACK;
      break;
    }
    if (st != DS_OK) {
      break;
    }
    u = item.vertex;
    if (u >= graph->vertex_count || state[u] != GRAPH_PENDING) {
      st = DS_ERR_CALLBACK;
      break;
    }
    state[u] = GRAPH_SETTLED;
    for (j = 0U; j < graph->vertices[u].edge_count && st == DS_OK; j++) {
      size_t to = graph->vertices[u].edges[j].to;
      double d;
      graph_pq_item_t next;
      if (state[to] == GRAPH_SETTLED) {
        continue;
      }
      if (!ds_distance_add(out_distances[u], graph->vertices[u].edges[j].weight,
                           &d)) {
        st = DS_ERR_OVERFLOW;
        break;
      }
      if (state[to] == GRAPH_PENDING && !(d < out_distances[to])) {
        continue;
      }
      out_distances[to] = d;
      out_previous[to] = u;
      next.distance = d;
      next.vertex = to;
      if (state[to] == GRAPH_PENDING) {
        st = ds_pq_update(&pq, handle[to], &next);
      } else {
        st = ds_pq_push(&pq, &next, &handle[to]);
        if (st == DS_OK) {
          state[to] = GRAPH_PENDING;
        }
      }
    }
  }
  ds_pq_destroy(&pq);
  ds_context_free(graph->context, handle);
  ds_context_free(graph->context, state);
  return st;
}
