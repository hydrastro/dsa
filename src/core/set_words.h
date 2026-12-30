#ifndef DS_INTERNAL_SET_WORDS_H
#define DS_INTERNAL_SET_WORDS_H

#include <dsa/core/platform.h>
#include <dsa/core/boolean.h>

/* Padding in a word is not part of the represented set or state. */
static bool ds_words_equal(const unsigned long *a, const unsigned long *b,
                           size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

static bool ds_indices_equal(const size_t *a, const size_t *b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

#endif /* DS_INTERNAL_SET_WORDS_H */
