#ifndef DS_INTERNAL_IMAGE_H
#define DS_INTERNAL_IMAGE_H

#include "octets.h"
#include <dsa/algorithms/hash.h>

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

#if DS_NATIVE_OCTETS
#define image_crc32c ds_crc32c
#else
#include "crc32c_bits.h"

/* Only for validated or internally encoded octets. */
static unsigned long image_crc32c(unsigned long crc, const void *data,
                                  size_t n) {
  const unsigned char *p = (const unsigned char *)data;
  unsigned long c = (crc & 0xFFFFFFFFUL) ^ 0xFFFFFFFFUL;
  while (n != 0) {
    c = crc32c_bits(c, *p++, DS_OCTET_BITS);
    n--;
  }
  return c ^ 0xFFFFFFFFUL;
}
#endif

#endif /* DS_INTERNAL_IMAGE_H */
