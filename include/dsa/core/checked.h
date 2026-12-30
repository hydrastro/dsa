#ifndef DS_CHECKED_H
#define DS_CHECKED_H

/*
 * Checked size arithmetic and alignment.
 *
 * Every function returns false (leaving *out unspecified) instead of
 * wrapping, so layouts can be validated as a whole before anything is
 * allocated: an allocator that never fails cannot repair a wrapped size.
 *
 * ds_max_align_t is a union of the C89 types with the strictest alignment
 * requirements. Use the offset of a member following a char to measure
 * alignment. A 12-byte long double can have 4-byte alignment.
 */

#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef union ds_max_align {
  short s;
  int i;
  long l;
  float fl;
  double d;
  long double ld;
  void *p;
  struct ds_align_probe *object;
  void (*f)(void);
} ds_max_align_t;

struct ds_align_probe {
  char byte;
  ds_max_align_t value;
};

#define DS_MAX_ALIGN offsetof(struct ds_align_probe, value)

/* True when unsigned n exceeds 2^32 - 1. Each shift must be valid
 * even if the promoted operand has only 16 bits. Evaluate n once. */
#define DS_ABOVE_U32(n) ((((((n) >> 8) >> 8) >> 8) >> 8) != 0)

bool ds_size_add(size_t a, size_t b, size_t *out);
bool ds_size_mul(size_t a, size_t b, size_t *out);
/* a * b + c */
bool ds_size_mul_add(size_t a, size_t b, size_t c, size_t *out);
/* n rounded up to a multiple of align (align > 0) */
bool ds_size_align(size_t n, size_t align, size_t *out);
/* is align a power of two */
bool ds_size_is_pow2(size_t align);
/* Signed arithmetic without undefined overflow; output unchanged on failure.
 */
bool ds_long_add(long a, long b, long *out);
bool ds_long_sub(long a, long b, long *out);
/* Address helpers assume a flat address space measured in C bytes.
 * DS_ADDRESS_TYPE can supply an unsigned address type at library build
 * time. The default uses size_t for same-width pointers and the compiler's
 * __UINTPTR_TYPE__ when sizes differ and the compiler provides it.
 * Return the offset for a pointer inside the half-open byte span, excluding
 * the end. NULL arguments and foreign pointers return false. */
bool ds_ptr_offset(const void *base, size_t bytes, const void *p, size_t *out);
/* is the address of p a multiple of align */
bool ds_ptr_aligned(const void *p, size_t align);
/* bytes to add to address p to reach a multiple of align */
size_t ds_ptr_padding(const void *p, size_t align);

#ifdef __cplusplus
}
#endif

#endif /* DS_CHECKED_H */
