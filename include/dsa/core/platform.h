#ifndef DS_PLATFORM_H
#define DS_PLATFORM_H

#include <dsa/core/status.h>
#include <limits.h>
#include <stddef.h>

/* sizeof, allocator sizes and memory operations count C bytes. Serialized
 * octets have exactly eight bits, regardless of the native byte width. */
#define DS_OCTET_BITS 8
#define DS_NATIVE_OCTETS (CHAR_BIT == DS_OCTET_BITS)

/* Value bits, independent of padding. Two shifts are valid even when
 * unsigned long has only the minimum 32 value bits required by C89. */
#define DS_ULONG_IS_32 (ULONG_MAX == 0xFFFFFFFFUL)
#define DS_ULONG_AT_LEAST_64 (((ULONG_MAX >> 16) >> 16) >= 0xFFFFFFFFUL)
#define DS_ULONG_IS_64 (((ULONG_MAX >> 16) >> 16) == 0xFFFFFFFFUL)

/* Storage includes padding. Use this constant expression for array
 * bounds, and the value widths below for shifts and packed data. */
#define DS_STORAGE_BITS(type) (sizeof(type) * CHAR_BIT)

/* Number of C bytes for a packed bitmap. Works at SIZE_MAX and in
 * constant expressions. The argument must have no side effects. */
#define DS_BYTES_FOR_BITS(n) ((n) / CHAR_BIT + ((n) % CHAR_BIT != 0))

/* Each decimal digit beyond the first accounts for more than three
 * bits. This bound excludes a sign and the terminating NUL. */
#define DS_DECIMAL_DIGITS(type) (DS_STORAGE_BITS(type) / 3 + 1)

#ifdef __cplusplus
extern "C" {
#endif

/* Validate count unsigned char elements for a format that stores one
 * octet per element. A null pointer is valid only for an empty span.
 * DS_ERR_RANGE means a value exceeds 255. No scan on eight-bit hosts. */
ds_status_t ds_octets_validate(const void *data, size_t count);

unsigned int ds_ulong_value_bits(void);
unsigned int ds_size_value_bits(void);

#ifdef __cplusplus
}
#endif

/* These expressions can call the width functions on unusual targets.
 * Neither requires a particular relationship between size_t and long. */
#if DS_ULONG_IS_32
#define DS_ULONG_BITS 32U
#elif DS_ULONG_IS_64
#define DS_ULONG_BITS 64U
#else
#define DS_ULONG_BITS ds_ulong_value_bits()
#endif

#ifdef __SIZE_WIDTH__
#define DS_SIZE_BITS ((unsigned int)__SIZE_WIDTH__)
#else
#define DS_SIZE_BITS ds_size_value_bits()
#endif

#endif /* DS_PLATFORM_H */
