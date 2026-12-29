#include <dsa/core/platform.h>

ds_status_t ds_octets_validate(const void *data, size_t count) {
  if (data == NULL && count != 0) {
    return DS_ERR_NULL;
  }
#if !DS_NATIVE_OCTETS
  {
    const unsigned char *p = (const unsigned char *)data;
    while (count != 0) {
      if (*p++ > 255U) {
        return DS_ERR_RANGE;
      }
      count--;
    }
  }
#endif
  return DS_OK;
}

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
