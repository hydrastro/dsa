#ifndef DS_TRIE_H
#define DS_TRIE_H

#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <stdarg.h>
#include <dsa/core/boolean.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ds_trie_node {
  size_t data_slice;
  struct ds_trie_node *parent;
  void *children;
  bool is_terminal;
  void *terminal_data;
} ds_trie_node_t;

/*
 * Child stores. Each node keeps its children in a store, keyed by slice:
 * a hash table (below), a Robin Hood map or a sorted vector
 * (trie_stores.h), or your own ds_trie_store_ops_t.
 *
 * next(store, after) gives the child that follows after in the store's
 * order, the first child for after NULL, NULL past the last. Inserting
 * or removing a child must preserve the relative order of the others.
 * The trie uses this cursor for traversal, rollback, copy and destruction.
 * create must publish a non-NULL store on success. Both create and insert
 * return DS_OK or a negative status. A failed operation
 * owns its unfinished storage and leaves the store unchanged. Insertion
 * receives an absent slice. Remove detaches an existing child without
 * allocating or failing. Destroy frees only store storage, never nodes.
 * During destruction only the slice and address of a child are usable.
 *
 * ds_trie_apply and ds_trie_walk visit descendants in postorder. A callback
 * may detach and free an already visited node. Keep unvisited nodes alive.
 */
typedef struct ds_trie_node *(*ds_trie_next_fn)(void *store,
                                             const struct ds_trie_node *after);
struct ds_trie;
typedef struct ds_trie_store_ops {
  ds_trie_node_t *(*search)(void *store, size_t slice);
  ds_status_t (*create)(struct ds_trie *trie, size_t size, void **out);
  ds_status_t (*insert)(void *store, ds_trie_node_t *node);
  void (*remove)(void *store, ds_trie_node_t *node);
  void (*destroy)(void *store);
  size_t (*get_size)(void *store);
  ds_trie_next_fn next;
} ds_trie_store_ops_t;

typedef struct ds_trie {
  ds_trie_node_t *root;
  size_t num_splits;
  ds_trie_store_ops_t store; /* copied from the configuration */
  ds_context_t *context;
} ds_trie_t;

typedef struct ds_trie_config {
  size_t num_splits;
  const ds_trie_store_ops_t *store_ops;

  ds_context_t *context;
} ds_trie_config_t;

const ds_trie_store_ops_t *ds_trie_hash_store_ops(void);
void ds_trie_config_init(ds_trie_config_t *config);
ds_trie_t *ds_trie_create_hash(size_t num_splits, ds_context_t *context);
/* Insert returns DS_OK for a new key and DS_EXISTS for replacement.
 * The direct get form clears its output on absence or error. */
ds_status_t ds_trie_insert(ds_trie_t *trie, void *data,
                           size_t (*get_slice)(void *, size_t),
                           bool (*has_slice)(void *, size_t));
ds_status_t ds_trie_get(ds_trie_t *trie, void *data,
                        size_t (*get_slice)(void *, size_t),
                        bool (*has_slice)(void *, size_t),
                        ds_trie_node_t **out_node);
ds_status_t ds_trie_remove(ds_trie_t *trie, void *data,
                           size_t (*get_slice)(void *, size_t),
                           bool (*has_slice)(void *, size_t));
void ds_trie_destroy(ds_trie_t *trie);

/* Allocation through the trie context, shared by its child stores.
 * Custom stores should use these helpers or inherit trie->context. */
void *ds_trie_alloc(ds_trie_t *trie, size_t size);
void ds_trie_free(ds_trie_t *trie, void *ptr);

ds_trie_node_t *ds_trie_search(ds_trie_t *trie, void *data,
                               size_t (*get_slice)(void *, size_t),
                               bool (*has_slice)(void *, size_t));
/* Supply a live node. Nonterminal nodes and nodes from a different trie
 * return DS_NOT_FOUND. A destroy callback may release the payload only.
 * Removing a prefix preserves descendants and clears its terminal data. */
ds_status_t ds_trie_delete_node(ds_trie_t *trie, ds_trie_node_t *node);
ds_status_t ds_trie_destroy_node(ds_trie_t *trie, ds_trie_node_t *node,
                          void (*destroy)(ds_trie_t *, ds_trie_node_t *,
                                          va_list *));
void ds_trie_destroy_trie(ds_trie_t *trie,
                          void (*destroy)(ds_trie_t *, ds_trie_node_t *,
                                          va_list *));
void ds_trie_apply(ds_trie_t *trie, ds_trie_node_t *node,
                   void (*f)(ds_trie_t *, ds_trie_node_t *, va_list *), ...);
/* Pre-order iteration over the nodes below top (top excluded), parents
 * before their children: node NULL gives the first, NULL ends it. To prune while iterating, get
 * the next node before detaching the current one, which by then must have
 * no children. Insertions may or may not come up. */
ds_trie_node_t *ds_trie_preorder_next(ds_trie_t *trie, ds_trie_node_t *top,
                                      ds_trie_node_t *node);
/* Postorder traversal below node, excluding node itself. */
void ds_trie_walk(ds_trie_t *trie, ds_trie_node_t *node, ds_trie_next_fn next,
                  void (*f)(ds_trie_t *, ds_trie_node_t *, va_list *),
                  va_list *args);
/* Typed key extraction: DS_OK produces one slice, DS_STOP ends the key;
 * negative errors abort, other positive statuses are callback errors.
 * Extraction must be deterministic for one call. NULL data is passed through
 * to the policy. Insert borrows data and rolls back newly created nodes on
 * failure; updates return DS_EXISTS. out_previous (optional) is set only on
 * success, NULL for a new key. Get leaves out unchanged on absence/error.
 * Remove returns borrowed payload through optional out_data and never destroys
 * it. */
typedef ds_status_t (*ds_trie_slice_fn)(void *data, size_t index,
                                        size_t *slice, void *user);
typedef ds_status_t (*ds_trie_visit_fn)(ds_trie_t *, ds_trie_node_t *,
                                        void *user);
typedef ds_status_t (*ds_trie_clone_fn)(void *data, void **out, void *user);
typedef void (*ds_trie_data_destroy_fn)(void *data, void *user);
ds_status_t ds_trie_create_config(const ds_trie_config_t *config,
                                  ds_trie_t **out);
ds_status_t ds_trie_insert_with(ds_trie_t *trie, void *data,
                                ds_trie_slice_fn slice, void *user,
                                void **out_previous);
ds_status_t ds_trie_get_with(ds_trie_t *trie, void *data,
                             ds_trie_slice_fn slice, void *user,
                             ds_trie_node_t **out);
ds_status_t ds_trie_remove_with(ds_trie_t *trie, void *data,
                                ds_trie_slice_fn slice, void *user,
                                void **out_data);
/* Checked walk includes top; preorder when postorder is false. Visitors must
 * not mutate/destroy the trie. Destroy invokes the callback on terminal payloads (including a
 * stored NULL), then releases the tree. */
ds_status_t ds_trie_walk_with(ds_trie_t *trie, ds_trie_node_t *top,
                              bool postorder, ds_trie_visit_fn visit,
                              void *user);
ds_status_t ds_trie_destroy_with(ds_trie_t *trie,
                                 ds_trie_data_destroy_fn destroy, void *user);
/* Config NULL inherits store/owner; an explicit config may select a different
 * child store and owner. Both stores must provide next. clone/destroy are both
 * NULL for a borrowed copy, or both non-NULL for an owning copy. DS_OK may
 * clone a NULL payload. Failed callbacks own unfinished outputs; completed
 * payloads are rolled back. Positive callback statuses map to DS_ERR_CALLBACK.
 * Output is NULL on failure; source is unchanged. Release owning results
 * through destroy_with using the matching payload policy. */
ds_status_t ds_trie_clone(ds_trie_t *trie, ds_trie_clone_fn clone,
                          ds_trie_data_destroy_fn destroy, void *user,
                          ds_trie_t **out);
ds_status_t ds_trie_clone_with(ds_trie_t *trie, ds_trie_clone_fn clone,
                               ds_trie_data_destroy_fn destroy, void *user,
                               const ds_trie_config_t *config,
                               ds_trie_t **out);

#ifdef __cplusplus
}
#endif

#endif /* DS_TRIE_H */
