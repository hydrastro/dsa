#ifndef DS_INTERNAL_COORDINATES_H
#define DS_INTERNAL_COORDINATES_H

#include <dsa/core/boolean.h>
#include <stddef.h>

/* Exact coordinate equality, independent of signed zero and padding.
 * Neither ordered comparison holds for a NaN. */
static bool ds_coordinates_equal(const double *a, const double *b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (!(a[i] <= b[i] && a[i] >= b[i])) {
      return false;
    }
  }
  return true;
}

#endif /* DS_INTERNAL_COORDINATES_H */
