#ifndef DS_INTERNAL_IMAGE32_H
#define DS_INTERNAL_IMAGE32_H

#include "octets.h"

/* Each element in an image is one octet. Callers validate input spans
 * before decoding fields, including data supplied by a reader callback. */
static void image_put32(unsigned char *p, unsigned long v) {
  p[0] = (unsigned char)(v & 0xFFUL);
  p[1] = (unsigned char)((v >> 8) & 0xFFUL);
  p[2] = (unsigned char)((v >> 16) & 0xFFUL);
  p[3] = (unsigned char)((v >> 24) & 0xFFUL);
}

static unsigned long image_get32(const unsigned char *p) {
  return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
         ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

#endif /* DS_INTERNAL_IMAGE32_H */
