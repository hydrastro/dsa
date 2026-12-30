#ifndef DS_STR_H
#define DS_STR_H

#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <stdarg.h>
#include <dsa/core/boolean.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ds_str {
  char *buf;
  size_t len;
  size_t cap;
  ds_context_t *context; /* borrowed allocation owner */
} ds_str_t;

size_t ds_str_len(const ds_str_t *s);
size_t ds_str_cap(const ds_str_t *s);
/* cstr supplies an empty string for a NULL or unallocated string. data
 * returns NULL when there is no writable storage. Both views are borrowed. */
const char *ds_str_cstr(const ds_str_t *s);
char *ds_str_data(ds_str_t *s);

ds_str_t *ds_str_create(ds_context_t *context);
ds_str_t *ds_str_with_capacity(size_t cap, ds_context_t *context);
ds_str_t *ds_str_from(const void *data, size_t n, ds_context_t *context);
void ds_str_destroy(ds_str_t *s);
void ds_str_clear(ds_str_t *s);
void ds_str_delete(ds_str_t *s);
ds_status_t ds_str_reserve(ds_str_t *s, size_t need);
ds_status_t ds_str_shrink_to_fit(ds_str_t *s);
/* The bytes given to append, insert and assign, and the arguments of the
 * formatted appends, may lie in the string itself (a copy of a part of it):
 * they are read as they were before the call. */
ds_status_t ds_str_append(ds_str_t *s, const void *data, size_t n);
ds_status_t ds_str_append_cstr(ds_str_t *s, const char *cstr);
ds_status_t ds_str_pushc(ds_str_t *s, int c);
ds_status_t ds_str_insert(ds_str_t *s, size_t pos, const void *data, size_t n);
ds_status_t ds_str_erase(ds_str_t *s, size_t pos, size_t n);
ds_str_t *ds_str_clone(ds_str_t *s);
ds_str_t *ds_str_clone_cap(ds_str_t *s);
int ds_str_cmp(ds_str_t *a, ds_str_t *b);
int ds_str_eq(ds_str_t *a, ds_str_t *b);
/* Find a nonempty native byte sequence. Forward search starts at start.
 * Reverse search uses [0, min(end, len)). The checked forms return
 * DS_NOT_FOUND for a miss and DS_ERR_INVALID for an empty needle.
 * Only DS_OK sets *out. The long forms return -1 on failure or if the
 * index does not fit in long. */
ds_status_t ds_str_find_ex(const ds_str_t *s, const void *needle, size_t n,
                           size_t start, size_t *out);
ds_status_t ds_str_rfind_ex(const ds_str_t *s, const void *needle, size_t n,
                            size_t end, size_t *out);
long ds_str_find(ds_str_t *s, const void *needle, size_t n, size_t start);
long ds_str_rfind(ds_str_t *s, const void *needle, size_t n, size_t start);
void ds_str_to_upper(ds_str_t *s);
void ds_str_to_lower(ds_str_t *s);
ds_status_t ds_str_clear_freebuf(ds_str_t *s);

/* printf formats, checked against their arguments where the compiler can
 * (DS_FORMAT_PRINTF) */
ds_status_t ds_str_append_vfmt(ds_str_t *s, const char *fmt,
                               va_list ap) DS_FORMAT_PRINTF(2, 0);
ds_status_t ds_str_append_fmt(ds_str_t *s, const char *fmt,
                              ...) DS_FORMAT_PRINTF(2, 3);

ds_status_t ds_str_reserve_exact(ds_str_t *s, size_t cap);
ds_status_t ds_str_assign(ds_str_t *s, const void *data, size_t n);
/* DS_EMPTY on an empty string. DS_ERR_RANGE leaves the string intact
 * if its last native byte cannot be represented as int. */
ds_status_t ds_str_pop(ds_str_t *s, int *out_ch);
ds_str_t *ds_str_slice(ds_str_t *s, size_t pos, size_t n);

char *ds_str_detach(ds_str_t *s, size_t *len_out, size_t *cap_out);
ds_status_t ds_str_adopt(ds_str_t *s, char *buf, size_t len, size_t cap);
void ds_str_free_external(ds_str_t *owner, void *p);

ds_status_t ds_str_adopt_safe(ds_str_t *s, char *buf, size_t len, size_t cap,
                              int has_room_for_nul);

/* Checked core operations distinguish invalid input, range, size overflow and
 * allocation failure. Edits and cross-owner swap are atomic on failure.
 * Source bytes may lie in the destination. Insert and erase reject ranges
 * outside the current string. */
ds_status_t ds_str_create_context(ds_context_t *context, ds_str_t **out);
/* Same-owner swap is O(1). Incompatible owners stage copies (O(capacity)
 * space) while preserving each string header's owner. */
ds_status_t ds_str_swap(ds_str_t *a, ds_str_t *b);
/* NULL context inherits the source owner; failed creation/clone sets out NULL.
 * The context must outlive all strings and detached buffers using it. */
ds_status_t ds_str_clone_with(const ds_str_t *s, bool keep_capacity,
                              ds_context_t *context, ds_str_t **out);
/* Detach transfers the buffer, including its owner policy. Free it through
 * ds_str_free_external while the original owner lives, or that same context /
 * allocator afterwards. Adopt requires compatible storage with cap+1 bytes;
 * interior aliases into the current buffer are forbidden. Safe adopt copies
 * when no NUL room exists (len == cap), leaving that external buffer owned by
 * its caller; otherwise it transfers ownership. Exact self-adoption is safe.
 */

#ifdef __cplusplus
}
#endif

#endif /* DS_STR_H */
