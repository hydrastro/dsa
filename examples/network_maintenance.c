/* Replace two cables in one maintenance window. Keep the existing network
 * available if a cable ID is wrong or the new forest cannot be built. */
#include <dsa/structures/dynamic_msf.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  static const ds_dyn_msf_edit_t initial[] = {
      {DS_EDGE_INSERT, 0, 1, 5.0, 0},
      {DS_EDGE_INSERT, 1, 2, 4.0, 0},
      {DS_EDGE_INSERT, 0, 2, 8.0, 0}};
  ds_dyn_msf_edit_t change[] = {
      {DS_EDGE_DELETE, 0, 0, 0, 0},
      {DS_EDGE_INSERT, 0, 1, 2.0, 0},
      {DS_EDGE_DELETE, 0, 0, 0, 0},
      {DS_EDGE_INSERT, 0, 2, 3.0, 0}};
  ds_dyn_msf_t network;
  ds_status_t st;
  size_t cables[3], applied[4], failed;

  st = ds_dyn_msf_init(&network, 3, NULL);
  if (st != DS_OK) {
    return EXIT_FAILURE;
  }
  st = ds_dyn_msf_apply_atomic(&network, initial, 3, cables, &failed);
  if (st == DS_OK) {
    printf("Initial cost %.0f\n", ds_dyn_msf_weight(&network));
    change[0].id = cables[0];
    change[2].id = cables[2];
    st = ds_dyn_msf_apply_atomic(&network, change, 4, applied, &failed);
    if (st == DS_OK) {
      printf("Cables %lu and %lu installed, new cost %.0f\n",
             (unsigned long)applied[1], (unsigned long)applied[3],
             ds_dyn_msf_weight(&network));
    }
  }
  if (st != DS_OK) {
    fprintf(stderr, "Batch cancelled (%s), cost still %.0f\n",
            ds_status_name(st), ds_dyn_msf_weight(&network));
  }
  ds_dyn_msf_destroy(&network);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
