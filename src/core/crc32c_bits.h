#ifndef DS_INTERNAL_CRC32C_BITS_H
#define DS_INTERNAL_CRC32C_BITS_H

static unsigned long crc32c_bits(unsigned long c, unsigned char v, int bits) {
  while (bits-- > 0) {
    unsigned long low = (c ^ (unsigned long)v) & 1UL;
    c = (c >> 1) ^ (low ? 0x82F63B78UL : 0UL);
    v = (unsigned char)(v >> 1);
  }
  return c;
}

#endif /* DS_INTERNAL_CRC32C_BITS_H */
