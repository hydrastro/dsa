#ifndef DS_INTERNAL_SPATIAL_HEAP_H
#define DS_INTERNAL_SPATIAL_HEAP_H

#include <stddef.h>

/* The caller's two output arrays form a max-heap. The farthest retained
 * candidate is at the root, so one comparison can prune a branch. */
static void spatial_sift(size_t *values, double *dist, size_t n, size_t value,
                         double d2) {
  size_t i = 0;
  while (i < n / 2) {
    size_t child = 2 * i + 1;
    if (child + 1 < n && dist[child + 1] > dist[child]) {
      ++child;
    }
    if (d2 >= dist[child]) {
      break;
    }
    dist[i] = dist[child];
    values[i] = values[child];
    i = child;
  }
  values[i] = value;
  dist[i] = d2;
}

/* Keep up to k nearest candidates. k is positive. */
static void spatial_offer(size_t *values, double *dist, size_t *found,
                          size_t k, size_t value, double d2) {
  size_t pos;
  if (*found == k) {
    if (d2 < dist[0]) {
      spatial_sift(values, dist, k, value, d2);
    }
    return;
  }
  pos = (*found)++;
  while (pos > 0 && dist[(pos - 1) / 2] < d2) {
    dist[pos] = dist[(pos - 1) / 2];
    values[pos] = values[(pos - 1) / 2];
    pos = (pos - 1) / 2;
  }
  dist[pos] = d2;
  values[pos] = value;
}

/* Place the farthest candidate in the last slot of the active prefix. */
static void spatial_extract(size_t *values, double *dist, size_t n) {
  size_t value = values[0];
  double d2 = dist[0];
  if (n > 1) {
    spatial_sift(values, dist, n - 1, values[n - 1], dist[n - 1]);
  }
  values[n - 1] = value;
  dist[n - 1] = d2;
}

#endif /* DS_INTERNAL_SPATIAL_HEAP_H */
