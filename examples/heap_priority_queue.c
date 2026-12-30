/*
 * Binary heap used as a min-priority-queue.
 *
 * insert places an embedded node into the heap; extract_root repeatedly
 * removes the smallest element under the supplied comparison, so draining the
 * heap yields ascending order.
 */
#include <dsa.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct job {
  ds_heap_node_t node;
  int cost;
} job_t;

static int compare_jobs(ds_heap_node_t *a, ds_heap_node_t *b) {
  int x = DS_CAST(a, job_t)->cost;
  int y = DS_CAST(b, job_t)->cost;
  return (x > y) - (x < y);
}

int main(void) {
  ds_heap_t *heap = ds_heap_create(16, NULL);
  int costs[6];
  int i;
  job_t records[6];

  if (heap == NULL) {
    return EXIT_FAILURE;
  }
  costs[0] = 5;
  costs[1] = 1;
  costs[2] = 4;
  costs[3] = 2;
  costs[4] = 6;
  costs[5] = 3;

  for (i = 0; i < 6; ++i) {
    records[i].cost = costs[i];
    if (ds_heap_insert(heap, &records[i].node, compare_jobs) != DS_OK) {
      ds_heap_destroy(heap, NULL);
      return EXIT_FAILURE;
    }
  }

  /* peek shows the current minimum without removing it */
  printf("min cost: %d\n", DS_CAST(ds_heap_peek_root(heap), job_t)->cost);

  /* draining the heap yields ascending costs */
  printf("drained order: ");
  while (!ds_heap_is_empty(heap)) {
    ds_heap_node_t *top =
        (ds_heap_node_t *)ds_heap_extract_root(heap, compare_jobs);
    job_t *j = DS_CAST(top, job_t);
    printf("%d ", j->cost);
  }
  printf("\n");

  ds_heap_destroy(heap, NULL);
  return EXIT_SUCCESS;
}
