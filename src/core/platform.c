#include <dsa/core/platform.h>

unsigned int ds_ulong_value_bits(void) {
  unsigned long value = ULONG_MAX;
  unsigned int bits = 0;
  while (value != 0) {
    value >>= 1;
    bits++;
  }
  return bits;
}

unsigned int ds_size_value_bits(void) {
  size_t value = (size_t)-1;
  unsigned int bits = 0;
  while (value != 0) {
    value >>= 1;
    bits++;
  }
  return bits;
}
