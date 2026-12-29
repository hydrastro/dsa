#ifndef DS_INTERNAL_CODEC_H
#define DS_INTERNAL_CODEC_H

#include "octets.h"
#include <dsa/core/checked.h>

/* The compression formats use a big-endian four-octet original length.
 * Shift in unsigned long, including when size_t has fewer than 32 bits. */
static void codec_put_length(unsigned char *p, unsigned long n) {
  p[0] = (unsigned char)((n >> 24) & 255UL);
  p[1] = (unsigned char)((n >> 16) & 255UL);
  p[2] = (unsigned char)((n >> 8) & 255UL);
  p[3] = (unsigned char)(n & 255UL);
}

static ds_status_t codec_get_length(const unsigned char *p, size_t n,
                                    size_t header, size_t *count) {
  unsigned long value;
  if (n < header) {
    return DS_ERR_INVALID;
  }
  if (n - header > (size_t)-1 / 8) {
    return DS_ERR_OVERFLOW;
  }
  if (!DS_OCTETS_FIT(p, n)) {
    return DS_ERR_RANGE;
  }
  value = ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
          ((unsigned long)p[2] << 8) | (unsigned long)p[3];
  if ((unsigned long)(size_t)value != value) {
    return DS_ERR_OVERFLOW;
  }
  *count = (size_t)value;
  return DS_OK;
}

#endif /* DS_INTERNAL_CODEC_H */
