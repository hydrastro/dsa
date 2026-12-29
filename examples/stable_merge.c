#include <dsa/algorithms/kway_merge.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct reading {
  unsigned long time;
  const char *sensor;
} reading_t;

static int by_time(const void *a, const void *b, void *user) {
  const reading_t *x = (const reading_t *)a;
  const reading_t *y = (const reading_t *)b;
  (void)user;
  return (x->time > y->time) - (x->time < y->time);
}

int main(void) {
  static const reading_t a[] = {{10, "A"}};
  static const reading_t b[] = {{8, "B"}, {10, "B"}, {12, "B"}};
  static const reading_t c[] = {{10, "C"}};
  static const void *const streams[] = {a, b, c};
  static const size_t lengths[] = {1, 3, 1};
  reading_t output[5];
  ds_status_t status;
  size_t i;

  /* A and C merge first. At time 10 the order is still A, B, C. */
  status = ds_optimal_merge_arrays(streams, lengths, 3, 2, sizeof(reading_t),
                                   by_time, NULL, output, NULL);
  if (status != DS_OK) {
    fprintf(stderr, "Merge failed (%d)\n", (int)status);
    return EXIT_FAILURE;
  }
  for (i = 0; i < 5; i++) {
    printf("%lu %s\n", output[i].time, output[i].sensor);
  }
  return EXIT_SUCCESS;
}
