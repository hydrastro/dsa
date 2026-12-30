#ifndef DS_FENWICK_TREE_H
#define DS_FENWICK_TREE_H

#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ds_fenwick_tree {
  long *data;
  size_t size;
  ds_context_t *context; /* borrowed allocation owner */
} ds_fenwick_tree_t;

/* Creation and cloning return NULL on allocation failure or size overflow. */

ds_fenwick_tree_t *ds_fenwick_tree_create(size_t size, ds_context_t *context);
/* Checked operations use half-open ranges. prefix(count) sums [0,count);
 * range(left,right) sums [left,right). Empty ranges give zero. Queries
 * cancel opposite-signed terms before checking overflow, so representable
 * results do not fail merely because a particular summation order overflows.
 * Updates stage affected sums before writing, in O(log n) time and bounded
 * word-depth scratch; allocation is not needed. Errors preserve tree/output.
 */
ds_status_t ds_fenwick_tree_update(ds_fenwick_tree_t *tree, size_t index,
                                   long delta);
ds_status_t ds_fenwick_tree_set(ds_fenwick_tree_t *tree, size_t index,
                                long value);
ds_status_t ds_fenwick_tree_prefix(const ds_fenwick_tree_t *tree, size_t count,
                                   long *out);
ds_status_t ds_fenwick_tree_range(const ds_fenwick_tree_t *tree, size_t left,
                                  size_t right, long *out);
ds_status_t ds_fenwick_tree_at(const ds_fenwick_tree_t *tree, size_t index,
                               long *out);
size_t ds_fenwick_tree_size(ds_fenwick_tree_t *tree);
void ds_fenwick_tree_clear(ds_fenwick_tree_t *tree);
ds_fenwick_tree_t *ds_fenwick_tree_clone(ds_fenwick_tree_t *tree);
void ds_fenwick_tree_destroy(ds_fenwick_tree_t *tree);

/* Context-owned internal storage; NULL context chooses the default.
 * The context must outlive the container. On failure *out is NULL. */
ds_status_t ds_fenwick_tree_create_context(size_t size, ds_context_t *context,
                                           ds_fenwick_tree_t **out);

#ifdef __cplusplus
}
#endif

#endif /* DS_FENWICK_TREE_H */
