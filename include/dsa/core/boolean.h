#ifndef DSA_CORE_BOOLEAN_H
#define DSA_CORE_BOOLEAN_H

/* C++ and C23 have keywords. Use the standard C header where available,
 * including GCC and Clang in C89 mode. DS_NO_STDBOOL selects the C89
 * representation for a whole C build, including application callbacks.
 * Pass true or false: an unsigned char does not normalize other integers. */
#if !defined(__cplusplus) && \
    (!defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L)
#if !defined(DS_NO_STDBOOL) && \
    (defined(__GNUC__) || defined(__clang__) || \
     (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L) || \
     (defined(_MSC_VER) && _MSC_VER >= 1800))
#include <stdbool.h>
#else
#if defined(bool) || defined(true) || defined(false)
#error "Use one boolean representation throughout the DSA build"
#endif
#define DSA_BOOL_IS_UCHAR 1
typedef unsigned char bool;
#define true 1
#define false 0
#endif
#endif

#ifndef DSA_BOOL_IS_UCHAR
#define DSA_BOOL_IS_UCHAR 0
#endif

#endif /* DSA_CORE_BOOLEAN_H */
