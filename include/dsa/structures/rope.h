#ifndef DS_ROPE_H
#define DS_ROPE_H

#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <dsa/core/status.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Rope: a binary tree of string fragments supporting efficient concatenation,
 * splitting, insertion, and deletion on large strings. Internal nodes carry a
 * weight equal to the total length of their left subtree, giving O(log n)
 * index/charAt. Leaves hold up to 64 bytes. Every edit maintains AVL balance
 * by preparing new paths over reference-counted immutable subtrees, then
 * publishing the root; failure leaves the rope unchanged. Indexing is
 * O(log leaves), joining O(log leaves), building inserted text O(bytes).
 * Split-based edits have an O(log^2 leaves) conservative bound in addition
 * to copying inserted text. All recursion is bounded by balanced height.
 * Indices and lengths are byte offsets.
 */

typedef struct ds_rope ds_rope_t;

/* Context owns all internal storage and must outlive the container. NULL
 * context selects the default. On failure *out is NULL. The context is
 * borrowed. */
ds_status_t ds_rope_create_context(ds_context_t *context, ds_rope_t **out);

ds_rope_t *ds_rope_create(ds_context_t *context);
ds_rope_t *ds_rope_from_string(const char *str, size_t length,
                               ds_context_t *context);
size_t ds_rope_length(ds_rope_t *rope);
/* Number of levels, or zero for an empty or NULL rope. */
size_t ds_rope_depth(const ds_rope_t *rope);
/* character at index, or '\0' if out of range */
char ds_rope_char_at(ds_rope_t *rope, size_t index);
/* Checked edits; all inputs remain unchanged on failure. Text may be borrowed
 * from this rope. Indices past the end append; oversized deletions clamp.
 */
ds_status_t ds_rope_append(ds_rope_t *rope, const char *str, size_t length);
ds_status_t ds_rope_insert(ds_rope_t *rope, size_t index, const char *str,
                           size_t length);
ds_status_t ds_rope_delete(ds_rope_t *rope, size_t index, size_t count);
/* concatenate other onto the end of rope; other is emptied on success.
 * Self-concatenation or incompatible contexts are DS_ERR_INVALID. */
ds_status_t ds_rope_concat(ds_rope_t *rope, ds_rope_t *other);
ds_status_t ds_rope_rebalance(ds_rope_t *rope);
/* copy [index, index+count) into out (caller-provided), returns bytes copied
 */
size_t ds_rope_substring(ds_rope_t *rope, size_t index, size_t count,
                         char *out);
/* materialize the whole rope into a freshly allocated NUL-terminated buffer */
/* Release returned text with ds_rope_free_string(rope, text).
 * The rope retains no ownership of the returned text. */
char *ds_rope_to_string(ds_rope_t *rope);
/* Use the original, live rope to release a materialized string. */
ds_status_t ds_rope_free_string(const ds_rope_t *rope, char *text);
void ds_rope_destroy(ds_rope_t *rope);

/* Checked lookup distinguishes a stored NUL byte from an invalid index.
 * char_at preserves out on error; to_string clears out on failure. */
ds_status_t ds_rope_char_at_ex(ds_rope_t *rope, size_t index, char *out);
ds_status_t ds_rope_to_string_ex(ds_rope_t *rope, char **out);

#ifdef __cplusplus
}
#endif

#endif /* DS_ROPE_H */
