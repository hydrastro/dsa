#ifndef DS_INTERNAL_OCTETS_H
#define DS_INTERNAL_OCTETS_H

#include <dsa/core/platform.h>

/* Internal callers check pointer and length first. On an eight-bit
 * machine no validation pass over the input is needed. */
#if DS_NATIVE_OCTETS
#define DS_OCTETS_FIT(p, n) 1
#define DS_IS_OCTET(c) 1
#else
#define DS_OCTETS_FIT(p, n) (ds_octets_validate((p), (n)) == DS_OK)
#define DS_IS_OCTET(c) ((c) <= 255U)
#endif

/* A fixed number of low-to-high octets per native byte. Only the last
 * group can have padding. Used for hashing, never to size allocations. */
#define DS_BYTE_GROUPS (1U + (CHAR_BIT - 1U) / DS_OCTET_BITS)
#define DS_BYTE_GROUP(c, k) (((unsigned long)(c) >> ((k) * 8U)) & 255UL)

#endif /* DS_INTERNAL_OCTETS_H */
