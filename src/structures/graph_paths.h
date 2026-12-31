#ifndef DS_INTERNAL_GRAPH_PATHS_H
#define DS_INTERNAL_GRAPH_PATHS_H

#include "core/distance.h"
#include <dsa/structures/graph.h>

/* The distance DBL_MAX can denote a reachable vertex. Keep reachability
 * separate from cost, using one unsigned char per vertex in both variants. */
enum graph_path_state {
  GRAPH_UNSEEN = 0,
  GRAPH_PENDING,
  GRAPH_SETTLED
};

/* Both Dijkstra variants reject an invalid weight before allocating
 * scratch space or changing any output slot. */
static ds_status_t graph_dijkstra_inputs(const ds_graph_t *graph, size_t start,
                                         const double *distances,
                                         const size_t *previous, size_t capacity) {
  size_t i, j;
  if (graph == NULL || distances == NULL || previous == NULL) {
    return DS_ERR_NULL;
  }
  if (start >= graph->vertex_count || capacity < graph->vertex_count) {
    return DS_ERR_RANGE;
  }
  for (i = 0; i < graph->vertex_count; i++) {
    const ds_graph_vertex_t *v = &graph->vertices[i];
    for (j = 0; j < v->edge_count; j++) {
      double weight = v->edges[j].weight;
      if (!ds_weight_finite(weight)) {
        return DS_ERR_INVALID;
      }
      if (weight < 0.0) {
        return DS_ERR_RANGE;
      }
    }
  }
  return DS_OK;
}

#endif
