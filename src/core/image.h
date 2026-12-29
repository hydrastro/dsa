#ifndef DS_INTERNAL_IMAGE_H
#define DS_INTERNAL_IMAGE_H

#include "image32.h"
#include <dsa/algorithms/hash.h>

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
