#ifndef DS_INTERNAL_CHILD_INDEX_H
#define DS_INTERNAL_CHILD_INDEX_H

#include <dsa/core/checked.h>
#include <dsa/core/context.h>

/* Temporary adjacency lists for the succinct tree builders. All three
 * encodings preserve input order among siblings. A node has one parent,
 * so any cycle must be disjoint from the unique root. The traversal
 * checks that it reached all n nodes before publishing a result. */
typedef struct ds_child_index {
  size_t root;
  size_t *first;
  size_t *next;
} ds_child_index_t;

static void child_index_destroy(ds_child_index_t *index, ds_context_t *ctx) {
  ds_context_free(ctx, index->first);
  ds_context_free(ctx, index->next);
}

static ds_status_t child_index_init(ds_child_index_t *index,
                                    const size_t *parent, size_t n,
                                    ds_context_t *ctx) {
  const size_t none = (size_t)-1;
  size_t i, bytes;
  index->root = none;
  index->first = NULL;
  index->next = NULL;
  if (n == 0) {
    return DS_OK;
  }
  if (!ds_size_mul(n, sizeof(size_t), &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < n; i++) {
    if (parent[i] == none) {
      if (index->root != none) {
        return DS_ERR_INVALID;
      }
      index->root = i;
    } else if (parent[i] >= n || parent[i] == i) {
      return DS_ERR_INVALID;
    }
  }
  if (index->root == none) {
    return DS_ERR_INVALID;
  }
  index->first = (size_t *)ds_context_alloc(ctx, bytes);
  index->next = (size_t *)ds_context_alloc(ctx, bytes);
  if (index->first == NULL || index->next == NULL) {
    child_index_destroy(index, ctx);
    return DS_ERR_ALLOC;
  }
  for (i = 0; i < n; i++) {
    index->first[i] = none;
  }
  /* Prepend in reverse order so the first child has the lowest index. */
  for (i = n; i > 0; i--) {
    size_t v = i - 1;
    size_t p = parent[v];
    index->next[v] = p == none ? none : index->first[p];
    if (p != none) {
      index->first[p] = v;
    }
  }
  return DS_OK;
}

#endif /* DS_INTERNAL_CHILD_INDEX_H */
