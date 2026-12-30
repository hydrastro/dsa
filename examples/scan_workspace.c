/* Convert packet lengths to offsets with a fixed memory budget. */
#include <dsa/algorithms/scan.h>
#include <stdio.h>
#include <stdlib.h>

static void add(void *out, const void *left, const void *right, void *user) {
  (void)user;
  *(size_t *)out = *(const size_t *)left + *(const size_t *)right;
}

int main(void) {
  static const size_t zero = 0;
  static const ds_monoid_t sum = {sizeof(size_t), &zero, add, NULL, NULL, NULL};
  size_t packets[] = {3, 5, 2, 1, 4};
  size_t count = sizeof(packets) / sizeof(packets[0]);
  size_t workspace[10], required, total, i;
  size_t capacity = sizeof(workspace) / sizeof(workspace[0]);
  ds_status_t st;

  st = ds_scan_blelloch_workspace_size(&sum, count, NULL, &required);
  if (st != DS_OK || required > capacity) {
    return EXIT_FAILURE;
  }
  st = ds_scan_blelloch_with_workspace(&sum, packets, count, &total, NULL,
                                        workspace, capacity);
  if (st != DS_OK) {
    return EXIT_FAILURE;
  }
  for (i = 0; i < count; i++) {
    printf("Packet %lu starts at %lu\n", (unsigned long)i,
           (unsigned long)packets[i]);
  }
  printf("Total length %lu\n", (unsigned long)total);
  return EXIT_SUCCESS;
}
