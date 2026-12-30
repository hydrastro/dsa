#ifndef DS_LIST_H
#define DS_LIST_H

#include <dsa/core/iter.h>
#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <dsa/core/status.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ds_list_node {
  struct ds_list_node *next;
} ds_list_node_t;

typedef struct ds_linked_list {
  ds_list_node_t *head;
  ds_list_node_t *tail;
  ds_list_node_t *nil;
  size_t size;
  ds_context_t *context; /* borrowed allocation owner */
} ds_list_t;

/* NULL on allocation failure. */
/* Context owns all internal storage and must outlive the container. NULL
 * context selects the default. On failure *out is NULL. The context is
 * borrowed. */
ds_status_t ds_list_create_context(ds_context_t *context, ds_list_t **out);

ds_list_t *ds_list_create(ds_context_t *context);
ds_list_node_t *ds_list_search(ds_list_t *list, ds_list_node_t *node,
                               int (*compare)(ds_list_node_t *,
                                              ds_list_node_t *));
/* Insertion requires a detached node. The position may be nil (before it
 * appends, after it prepends). These operations check position or removal
 * target membership in O(n). DS_NOT_FOUND leaves the list unchanged.
 * destroy_node calls destroy only after a successful unlink. */
ds_status_t ds_list_insert_before(ds_list_t *list, ds_list_node_t *node,
                                  ds_list_node_t *next);
ds_status_t ds_list_insert_after(ds_list_t *list, ds_list_node_t *node,
                                 ds_list_node_t *prev);
ds_status_t ds_list_delete_node(ds_list_t *list, ds_list_node_t *node);
ds_status_t ds_list_destroy_node(ds_list_t *list, ds_list_node_t *node,
                                 void (*destroy)(ds_list_node_t *));
/* O(1) with a known position. The caller guarantees prev belongs to
 * this list or is its sentinel. */
ds_status_t ds_list_link_after_member(ds_list_t *list, ds_list_node_t *node,
                                      ds_list_node_t *prev);
void ds_list_delete(ds_list_t *list);
void ds_list_destroy(ds_list_t *list, void (*destroy)(ds_list_node_t *));
void ds_list_walk_forward(ds_list_t *list, ds_list_node_t *node,
                          void (*callback)(ds_list_node_t *));
/* Temporarily reverses links: callback must not inspect/traverse/mutate
 * the list or free its nodes. Links are restored when the walk returns. */
void ds_list_walk_backwards(ds_list_t *list, ds_list_node_t *node,
                            void (*callback)(ds_list_node_t *));
bool ds_list_is_empty(ds_list_t *list);
/* Strong failure guarantee: NULL from clone_node rolls back completed
 * clones through destroy_clone and returns DS_ERR_CALLBACK. All callbacks
 * are required. On any error *out is NULL and the source is unchanged. */
ds_status_t ds_list_clone(const ds_list_t *list,
                          ds_list_node_t *(*clone_node)(ds_list_node_t *),
                          void (*destroy_clone)(ds_list_node_t *),
                          ds_list_t **out);

/* Callback policies require stable topology during calls. Views are borrowed.
 * Walk stops on the first non-DS_OK result; find leaves out unchanged on
 * absence/error. Intrusive insertions require a detached non-sentinel node.
 * Checked pop returns DS_EMPTY without changing out. */
typedef ds_status_t (*ds_list_visit_fn)(ds_list_node_t *, void *);
typedef int (*ds_list_compare_fn)(ds_list_node_t *, ds_list_node_t *, void *);
typedef ds_status_t (*ds_list_clone_fn)(ds_list_node_t *, ds_list_node_t **,
                                        void *);
typedef void (*ds_list_destroy_fn)(ds_list_node_t *, void *);
ds_status_t ds_list_walk_with(ds_list_t *container, ds_list_visit_fn visit,
                              void *user);
ds_status_t ds_list_find_with(ds_list_t *container, ds_list_node_t *key,
                              ds_list_compare_fn compare, void *user,
                              ds_list_node_t **out);
/* NULL context inherits the source owner. Clone must return a fresh equivalent
 * node on DS_OK. A failing callback owns its unfinished node. Completed nodes
 * are rolled back via destroy; positive clone statuses map to DS_ERR_CALLBACK.
 * Output is NULL on failure. Destroy callbacks may release payloads but may
 * not inspect or mutate the container during destruction. */
ds_status_t ds_list_clone_with(const ds_list_t *container,
                               ds_list_clone_fn clone,
                               ds_list_destroy_fn destroy, void *user,
                               ds_context_t *context, ds_list_t **out);
void ds_list_destroy_with(ds_list_t *container, ds_list_destroy_fn destroy,
                          void *user);
ds_status_t ds_list_append(ds_list_t *container, ds_list_node_t *node);
ds_status_t ds_list_prepend(ds_list_t *container, ds_list_node_t *node);

/* Reverse walk temporarily reverses links in O(1) extra space. Visitors
 * must not inspect/traverse/change the container or free nodes; all links are
 * restored even on a visitor stop/error. */
ds_status_t ds_list_walk_reverse_with(ds_list_t *container,
                                      ds_list_visit_fn visit, void *user);

/* Both item.node and item.value borrow the intrusive node. */
ds_status_t ds_list_iter_init(const ds_list_t *list, ds_iter_t *it);

#ifdef __cplusplus
}
#endif

#endif /* DS_LIST_H */
