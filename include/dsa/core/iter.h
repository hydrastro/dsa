#ifndef DS_ITER_H
#define DS_ITER_H

#include <dsa/core/boolean.h>
#include <dsa/core/status.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A view expires on movement or destruction. NULL can be a valid value.
 * Size zero means empty or unspecified, according to the adapter. Index
 * counts items in this stream, including after filtering or chaining.
 * Only writable may be used for updates. Never modify structural links,
 * keys or the container itself during iteration. */
typedef struct ds_iter_item {
  const void *key;
  const void *value;
  const void *node;
  void *writable;
  size_t key_size;
  size_t value_size;
  size_t index;
} ds_iter_item_t;

typedef struct ds_iter ds_iter_t;
typedef ds_status_t (*ds_iter_step_fn)(ds_iter_t *iter, bool reverse,
                                       ds_iter_item_t *out);
typedef void (*ds_iter_release_fn)(void *user);
typedef ds_status_t (*ds_iter_predicate_fn)(const ds_iter_item_t *item,
                                            bool *keep, void *user);
typedef ds_status_t (*ds_iter_transform_fn)(const ds_iter_item_t *item,
                                            ds_iter_item_t *out, void *user);
typedef ds_status_t (*ds_iter_visit_fn)(const ds_iter_item_t *item, void *user);

#define DS_ITER_SIZED 1u
#define DS_ITER_BIDIRECTIONAL 2u
#define DS_ITER_INDEXED 4u
#define DS_ITER_MUTABLE 8u

/* A cursor points to a gap. Next reads the item to its right and moves
 * right. Prev reads the item to its left and moves left. Changing direction
 * returns the same item once. An indexed step uses out->index directly.
 * A custom step returns DS_OK, DS_STOP at exhaustion, or a negative error.
 * Only adapters update the fields below item. Do not copy a live handle. */
struct ds_iter {
  ds_iter_item_t item;
  const void *source;
  void *user;
  ds_iter_step_fn step;
  ds_iter_release_fn release;
  size_t position;
  size_t length;
  unsigned traits;
  ds_status_t status;
  bool active;
  union {
    const void *link;
    size_t stride;
    size_t coordinates[2];
    struct {
      const void *block;
      size_t offset;
    } scan;
    struct {
      size_t position;
      unsigned long key;
    } ordered;
    struct {
      ds_iter_t *input;
      ds_iter_t *second;
      ds_iter_t *parent; /* transient continuation, only while stepping */
      ds_iter_predicate_fn predicate;
      ds_iter_transform_fn transform;
    } stream;
  } cursor;
};

/* Initialize fresh storage. The step can use source and user. If supplied,
 * release(user) runs once on destruction, including after early termination.
 * INDEXED implies SIZED and BIDIRECTIONAL. A sized source yields exactly
 * length items. Its step is never called at an exhausted boundary. */
ds_status_t ds_iter_init(ds_iter_t *it, const void *source, void *user,
                         ds_iter_step_fn step, ds_iter_release_fn release,
                         unsigned traits, size_t length);
ds_status_t ds_iter_array(ds_iter_t *it, const void *base, size_t count,
                          size_t stride);
ds_status_t ds_iter_array_mut(ds_iter_t *it, void *base, size_t count,
                              size_t stride);

/* DS_OK publishes item. Exhaustion returns DS_STOP. Source errors remain
 * sticky. An unsupported operation or invalid seek preserves the cursor.
 * Seek positions before index, including length for reverse traversal. */
ds_status_t ds_iter_next(ds_iter_t *it);
ds_status_t ds_iter_prev(ds_iter_t *it);
ds_status_t ds_iter_seek(ds_iter_t *it, size_t index);
ds_status_t ds_iter_destroy(ds_iter_t *it);

/* Lazy forward-only adapters borrow distinct, disjoint inputs at their
 * current positions. Only advance the outer stream. Destroy outer handles
 * first, then their inputs. Built-in adapters use constant call stack
 * regardless of depth, with no allocation. Custom steps and callbacks
 * supply their own stack bounds. Filter and chain can
 * preserve writability. Map is read-only. Its callback may use caller
 * scratch that stays alive through consumption of the mapped item.
 * Predicates and transforms return DS_OK or a negative error. */
ds_status_t ds_iter_filter(ds_iter_t *out, ds_iter_t *input,
                           ds_iter_predicate_fn keep, void *user);
ds_status_t ds_iter_map(ds_iter_t *out, ds_iter_t *input,
                        ds_iter_transform_fn transform, void *user);
ds_status_t ds_iter_chain(ds_iter_t *out, ds_iter_t *first, ds_iter_t *second);

/* Find leaves the first match current, or returns DS_NOT_FOUND. For-each
 * returns DS_OK on exhaustion. A visitor can stop with DS_STOP or an error.
 * In either case the current item is consumed and next can resume. */
ds_status_t ds_iter_find(ds_iter_t *it, ds_iter_predicate_fn match, void *user);
ds_status_t ds_iter_for_each(ds_iter_t *it, ds_iter_visit_fn visit, void *user);

#ifdef __cplusplus
}
#endif
#endif /* DS_ITER_H */
