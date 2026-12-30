#ifndef DS_INTERNAL_ARRAY_SPAN_H
#define DS_INTERNAL_ARRAY_SPAN_H

#include <dsa/core/boolean.h>
#include <stddef.h>

/* Check a whole array before computing offsets or invoking a callback. */
static bool ds_span_fits(size_t count, size_t elem_size) {
  return elem_size != 0 && count <= (size_t)-1 / elem_size;
}

#endif /* DS_INTERNAL_ARRAY_SPAN_H */
