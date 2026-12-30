#ifndef DS_INTERNAL_VA_COPY_H
#define DS_INTERNAL_VA_COPY_H

#include <stdarg.h>

/* Resolve copy support after including the target's va_list declarations. */
#ifndef DS_VA_COPY
#if defined(va_copy)
#define DS_VA_COPY(dst, src) va_copy((dst), (src))
#elif defined(__va_copy)
#define DS_VA_COPY(dst, src) __va_copy((dst), (src))
#elif defined(__GNUC__) || defined(__clang__)
#define DS_VA_COPY(dst, src) __builtin_va_copy((dst), (src))
#elif defined(_MSC_VER)
#define DS_VA_COPY(dst, src) ((dst) = (src))
#else
#error "This module needs a safe way to copy va_list. Define DS_VA_COPY."
#endif
#endif

#endif /* DS_INTERNAL_VA_COPY_H */
