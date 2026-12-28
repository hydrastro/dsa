#ifndef DS_INTERNAL_WORD_H
#define DS_INTERNAL_WORD_H

#include <dsa/algorithms/bits.h>
#include <dsa/core/platform.h>

/* Keep hot word operations local when a compiler can lower them directly.
 * DS_WORD_CTZ requires a nonzero argument. */
#if !defined(DS_BITS_PORTABLE) && (defined(__GNUC__) || defined(__clang__))
#define DS_WORD_BUILTINS 1
#define DS_WORD_POPCOUNT(x) ((unsigned int)__builtin_popcountl(x))
#define DS_WORD_CTZ(x) ((unsigned int)__builtin_ctzl(x))
#else
#define DS_WORD_BUILTINS 0
#define DS_WORD_POPCOUNT(x) ds_popcount(x)
#define DS_WORD_CTZ(x) ds_ctz(x)
#endif

#endif /* DS_INTERNAL_WORD_H */
