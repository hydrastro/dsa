#ifndef DS_INTERNAL_RANDOM_INDEX_H
#define DS_INTERNAL_RANDOM_INDEX_H

#include <dsa/algorithms/elem.h>
#include <dsa/core/checked.h>
#include <dsa/core/platform.h>

/* A ds_random_func_t supplies 32 random bits per call. Reject the
 * incomplete last bucket, including when size_t is wider than long. */
static size_t ds_uniform_index(ds_random_func_t random, void *state,
                               size_t bound) {
  size_t word;
  size_t limit;
  unsigned int bits;
  if (bound <= 1) {
    return 0;
  }
  if (!DS_ABOVE_U32(bound)) {
    unsigned long b = (unsigned long)bound;
    unsigned long max = 0xFFFFFFFFUL;
    unsigned long last = max - (max - b + 1UL) % b;
    unsigned long x;
    do {
      x = random(state) & max;
    } while (x > last);
    return (size_t)(x % b);
  }
  if (!DS_ABOVE_U32(bound - 1)) {
    return (size_t)(random(state) & 0xFFFFFFFFUL);
  }
  limit = (size_t)-1 - ((size_t)-1 - bound + 1) % bound;
  do {
    word = (size_t)(random(state) & 0xFFFFFFFFUL);
    for (bits = 32; bits < DS_SIZE_BITS; bits += 32) {
      /* Keep each shift valid even on a 16-bit compiler. */
      word = (size_t)((((word + 0U) << 8) << 8) << 8 << 8);
      word |= (size_t)(random(state) & 0xFFFFFFFFUL);
    }
  } while (word > limit);
  return word % bound;
}

#endif /* DS_INTERNAL_RANDOM_INDEX_H */
