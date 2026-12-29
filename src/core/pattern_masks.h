#ifndef DS_INTERNAL_PATTERN_MASKS_H
#define DS_INTERNAL_PATTERN_MASKS_H

#include <dsa/core/platform.h>
#include <string.h>

/* A one-word pattern has at most one distinct symbol per value bit.
 * On a wide-byte machine, index only the symbols present in the pattern.
 * The mask for a missing symbol is always zero. */
typedef struct ds_pattern_masks {
#if DS_NATIVE_OCTETS
  unsigned long bits[256];
#else
  unsigned long bits[DS_STORAGE_BITS(unsigned long)];
  unsigned char keys[DS_STORAGE_BITS(unsigned long)];
  size_t used;
#endif
} ds_pattern_masks_t;

static void pattern_masks_init(ds_pattern_masks_t *m,
                               const unsigned char *pattern, size_t n) {
  size_t i;
#if DS_NATIVE_OCTETS
  memset(m->bits, 0, sizeof(m->bits));
  for (i = 0; i < n; i++) {
    m->bits[pattern[i]] |= 1UL << i;
  }
#else
  m->used = 0;
  for (i = 0; i < n; i++) {
    size_t j = m->used;
    unsigned char c = pattern[i];
    while (j > 0 && m->keys[j - 1] > c) {
      j--;
    }
    if (j != 0 && m->keys[j - 1] == c) {
      m->bits[j - 1] |= 1UL << i;
    } else {
      size_t k;
      for (k = m->used; k > j; k--) {
        m->keys[k] = m->keys[k - 1];
        m->bits[k] = m->bits[k - 1];
      }
      m->keys[j] = c;
      m->bits[j] = 1UL << i;
      m->used++;
    }
  }
#endif
}

static unsigned long pattern_mask(const ds_pattern_masks_t *m,
                                  unsigned char c) {
#if DS_NATIVE_OCTETS
  return m->bits[c];
#else
  size_t lo = 0, hi = m->used;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (m->keys[mid] < c) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < m->used && m->keys[lo] == c ? m->bits[lo] : 0;
#endif
}

#endif /* DS_INTERNAL_PATTERN_MASKS_H */
