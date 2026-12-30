#ifndef DS_INTERNAL_RESET_H
#define DS_INTERNAL_RESET_H

#include <dsa/core/context.h>

/* C initializes static objects with typed zeroes, including null pointers.
 * Clearing the representation byte by byte cannot make that guarantee. */
#define DS_RESET_OBJECT(type, object)                                         \
  do {                                                                        \
    static type const ds_zero_object = {0};                                   \
    (object) = ds_zero_object;                                                \
  } while (0)

#define DS_RESET_ARRAY(type, base, count)                                     \
  do {                                                                        \
    type *ds_zero_base = (base);                                              \
    size_t ds_zero_n = (count);                                          \
    size_t ds_zero_index;                                                     \
    for (ds_zero_index = 0; ds_zero_index < ds_zero_n; ds_zero_index++) {\
      DS_RESET_OBJECT(type, ds_zero_base[ds_zero_index]);                     \
    }                                                                         \
  } while (0)

#define DS_ALLOC_ZEROED(type, out, context, count)                            \
  do {                                                                        \
    size_t ds_alloc_length = (count);                                         \
    type *ds_alloc_base = (type *)ds_context_alloc_array(                     \
        (context), ds_alloc_length, sizeof(type));                            \
    if (ds_alloc_base != NULL) {                                              \
      DS_RESET_ARRAY(type, ds_alloc_base, ds_alloc_length);                   \
    }                                                                         \
    (out) = ds_alloc_base;                                                    \
  } while (0)

#endif
