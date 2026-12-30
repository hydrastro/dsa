#ifndef DS_INTERNAL_RETAIN_H
#define DS_INTERNAL_RETAIN_H

#include <dsa/core/boolean.h>
#include <stddef.h>

/* The caller holds a live reference and serializes access to its count. */
static bool ds_ref_retain(size_t *refs) {
  if (*refs == (size_t)-1) {
    return false;
  }
  ++*refs;
  return true;
}

#endif
