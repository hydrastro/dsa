#ifndef DS_INTERNAL_DISTANCE_H
#define DS_INTERNAL_DISTANCE_H

#include <float.h>
#include <dsa/core/boolean.h>

static bool ds_weight_finite(double w) {
  return w >= -DBL_MAX && w <= DBL_MAX;
}

/* Both operands are finite. Subtract the larger magnitude first so that
 * even a tiny positive increment at DBL_MAX is detected before addition. */
static bool ds_distance_add(double a, double b, double *out) {
  if (a > 0.0 && b > 0.0) {
    if (a > b ? b > DBL_MAX - a : a > DBL_MAX - b) {
      return false;
    }
  } else if (a < 0.0 && b < 0.0) {
    if (a < b ? b < -DBL_MAX - a : a < -DBL_MAX - b) {
      return false;
    }
  }
  *out = a + b;
  return true;
}

#endif
