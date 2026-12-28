#ifndef DS_PLATFORM_H
#define DS_PLATFORM_H

#include <limits.h>

/* sizeof, allocator sizes and memory operations count C bytes. Serialized
 * octets have exactly eight bits, regardless of the native byte width. */
#define DS_OCTET_BITS 8
#define DS_NATIVE_OCTETS (CHAR_BIT == DS_OCTET_BITS)

/* Value bits, independent of padding. Two shifts are valid even when
 * unsigned long has only the minimum 32 value bits required by C89. */
#define DS_ULONG_IS_32 (ULONG_MAX == 0xFFFFFFFFUL)
#define DS_ULONG_IS_64 (((ULONG_MAX >> 16) >> 16) == 0xFFFFFFFFUL)

#endif /* DS_PLATFORM_H */
