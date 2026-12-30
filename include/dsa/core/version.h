#ifndef DSA_CORE_VERSION_H
#define DSA_CORE_VERSION_H

#include <dsa/core/allocators.h>
#include <dsa/core/checked.h>
#include <dsa/core/iter.h>
#include <dsa/core/context.h>
#include <limits.h>

/* Source version and shared-library ABI are independent. Compare the ABI
 * with ds_abi_version() before exchanging public structs across a boundary. */
#define DSA_VERSION_STRING "0.0.0"
#define DSA_ABI_VERSION 5

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize a descriptor in the consuming translation unit. Check it
 * before exchanging objects with a separately built library. These probes
 * catch common layout differences, not every compiler or calling convention. */
typedef struct ds_abi_layout {
  size_t abi;
  size_t byte_bits;
  size_t uchar_bool;
  size_t bool_size;
  size_t int_size;
  size_t long_size;
  size_t size_size;
  size_t pointer_size;
  size_t double_size;
  size_t long_double_size;
  size_t status_size;
  size_t alignment;
  size_t context_size;
  size_t reporter_offset;
  size_t arena_size;
  size_t pool_size;
  size_t iterator_size;
} ds_abi_layout_t;

#define DSA_ABI_LAYOUT_INIT                                                  \
  {                                                                         \
    DSA_ABI_VERSION, CHAR_BIT, DSA_BOOL_IS_UCHAR, sizeof(bool), sizeof(int), \
        sizeof(long), sizeof(size_t), sizeof(void *), sizeof(double),         \
        sizeof(long double), sizeof(ds_status_t), DS_MAX_ALIGN,              \
        sizeof(ds_context_t), offsetof(ds_context_t, reporter),              \
        sizeof(ds_arena_t), sizeof(ds_pool_t), sizeof(ds_iter_t)             \
  }

/* The return type is independent of the selected boolean representation. */
int ds_abi_matches(const ds_abi_layout_t *caller);

#define DSA_BUILD_DEFAULT_HEAP 0x01u
#define DSA_BUILD_UCHAR_BOOL 0x02u
#define DSA_BUILD_NATIVE_OCTETS 0x04u
unsigned int ds_build_features(void);

const char *ds_version_string(void);
unsigned int ds_abi_version(void);

#ifdef __cplusplus
}
#endif

#endif
