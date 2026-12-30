/* Replace a link only when both the removal and insertion are possible. */
#include <dsa/structures/dynamic_connectivity.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  static const ds_edge_edit_t updates[] = {
      {1, 2, DS_EDGE_DELETE}, {0, 2, DS_EDGE_INSERT}};
  ds_dynconn_t graph;
  size_t failed;
  bool connected = false;
  ds_status_t st = ds_dc_init(&graph, 3, NULL);
  if (st != DS_OK) {
    return EXIT_FAILURE;
  }
  st = ds_dc_insert(&graph, 0, 1);
  if (st == DS_OK) {
    st = ds_dc_insert(&graph, 1, 2);
  }
  if (st == DS_OK) {
    st = ds_dc_apply_atomic(&graph, updates, 2, &failed);
    if (st != DS_OK && failed < 2) {
      fprintf(stderr, "Rejected edge %lu to %lu\n",
              (unsigned long)updates[failed].u, (unsigned long)updates[failed].v);
    }
  }
  if (st == DS_OK) {
    st = ds_dc_connected_checked(&graph, 1, 2, &connected);
  }
  if (st == DS_OK) {
    puts(connected ? "Route available" : "No route");
  } else {
    fprintf(stderr, "%s\n", ds_status_name(st));
  }
  ds_dc_destroy(&graph);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
