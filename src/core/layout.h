#ifndef DS_INTERNAL_LAYOUT_H
#define DS_INTERNAL_LAYOUT_H

#include <dsa/core/checked.h>

/* Lay out an array at the next aligned offset. The caller budgets any
 * padding before the base separately. Use the same offsets for sizing and
 * placement so no unchecked arithmetic is repeated when binding a buffer. */
static bool ds_layout_array(size_t *end, size_t count, size_t width,
                            size_t *offset) {
  return ds_size_align(*end, DS_MAX_ALIGN, offset) &&
         ds_size_mul_add(count, width, *offset, end);
}

#endif /* DS_INTERNAL_LAYOUT_H */
