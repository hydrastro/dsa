#ifndef DS_INTERNAL_IMAGE64_H
#define DS_INTERNAL_IMAGE64_H

#include "image32.h"
#include <dsa/core/boolean.h>

/* Split the 32-bit shifts for machines with 32-bit unsigned long. */
static void image_put64(unsigned char *p, unsigned long v) {
  image_put32(p, v & 0xFFFFFFFFUL);
  image_put32(p + 4, ((v >> 16) >> 16) & 0xFFFFFFFFUL);
}

static bool image_get64(const unsigned char *p, unsigned long *out) {
  unsigned long hi = image_get32(p + 4);
  unsigned long upper = (hi << 16) << 16;
  if (((upper >> 16) >> 16) != hi) {
    return false;
  }
  *out = image_get32(p) | upper;
  return true;
}

#endif /* DS_INTERNAL_IMAGE64_H */
