#ifndef DS_STR_INTERNAL_H
#define DS_STR_INTERNAL_H

#include <dsa/structures/str.h>

typedef struct {
  unsigned long a, b;
} ds__range;

int ds__view_in_set(unsigned char c, const unsigned char *set, size_t n);

int ds__is_nonchar(unsigned long cp);
int ds__decode_one(const unsigned char *s, size_t n, size_t *adv,
                   unsigned long *out, unsigned int flags);
size_t ds__encode_one(unsigned long cp, unsigned char out[4]);
unsigned char ds__ascii_lower(unsigned char c);
unsigned char ds__ascii_upper(unsigned char c);
unsigned char ds__ascii_fold(unsigned char c);
int ds__is_c0_c1(unsigned long cp);
int ds__in_ranges(unsigned long cp, const ds__range *r, size_t n);

int ds__in_set(unsigned char c, const unsigned char *set, size_t n);
/* the maximal suffix of x[0..m) under the byte order (_rev: the reversed
 * order): *ms gets where it starts, *p its period (two-way matching) */
void ds__maximal_suffix(const unsigned char *x, size_t m, int *ms, int *p);
void ds__maximal_suffix_rev(const unsigned char *x, size_t m, int *ms, int *p);

#endif
