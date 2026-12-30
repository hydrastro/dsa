#include "core/requests.h"
#include "core/callback.h"
#include "core/va_copy.h"
#include <dsa/structures/hash_table.h>
#include <dsa/structures/trie.h>
#include <dsa/core/boolean.h>
#include <stdlib.h>

static int trie_hash_table_compare_slice(void *a, void *b) {
  size_t x = *(const size_t *)a;
  size_t y = *(const size_t *)b;
  return (x > y) - (x < y);
}

/* ---- walks over stores with next: no recursion ---- */

/* The first node of node's subtree in post-order: down through first
 * children. */
static ds_trie_node_t *trie_post_first(ds_trie_next_fn next,
                                       ds_trie_node_t *node) {
  ds_trie_node_t *child = next(node->children, NULL);
  while (child != NULL) {
    node = child;
    child = next(node->children, NULL);
  }
  return node;
}

/* The node after node in the post-order of top's subtree (top excluded),
 * or NULL. Asked before node is handed to a callback that may free it. */
static ds_trie_node_t *trie_post_next(ds_trie_next_fn next,
                                      const ds_trie_node_t *top,
                                      ds_trie_node_t *node) {
  ds_trie_node_t *parent = node->parent;
  ds_trie_node_t *sibling = next(parent->children, node);
  if (sibling != NULL) {
    return trie_post_first(next, sibling);
  }
  return parent == top ? NULL : parent;
}

/* The node after node in the pre-order of top's subtree (top excluded),
 * or NULL; node top gives the first. */
static ds_trie_node_t *trie_pre_next(ds_trie_next_fn next,
                                     const ds_trie_node_t *top,
                                     ds_trie_node_t *node) {
  ds_trie_node_t *child = next(node->children, NULL);
  if (child != NULL) {
    return child;
  }
  while (node != top) {
    ds_trie_node_t *sibling = next(node->parent->children, node);
    if (sibling != NULL) {
      return sibling;
    }
    node = node->parent;
  }
  return NULL;
}

void ds_trie_walk(ds_trie_t *trie, ds_trie_node_t *node, ds_trie_next_fn next,
                  void (*f)(ds_trie_t *, ds_trie_node_t *, va_list *),
                  va_list *args) {
  ds_trie_node_t *current;
  ds_trie_node_t *following;
  if (node == NULL || next == NULL || f == NULL) {
    return; /* trie is only passed on to f, and may be NULL */
  }
  current = trie_post_first(next, node);
  if (current == node) {
    return;
  }
  for (;;) {
    following = trie_post_next(next, node, current);
    if (args != NULL) {
      va_list copy;
      DS_VA_COPY(copy, *args);
      f(trie, current, &copy);
      va_end(copy);
    } else {
      f(trie, current, NULL);
    }
    if (following == NULL) {
      return;
    }
    current = following;
  }
}

ds_trie_node_t *ds_trie_preorder_next(ds_trie_t *trie, ds_trie_node_t *top,
                                      ds_trie_node_t *node) {
  if (trie == NULL || top == NULL || trie->store.next == NULL) {
    return NULL;
  }
  return trie_pre_next(trie->store.next, top, node != NULL ? node : top);
}

/* A hash bucket can refer to the slice in an earlier sibling. Keep
 * all keys alive until their stores have gone. Reuse parent links after
 * finding each successor to assemble an allocation-free release list. */
static void trie_free_nodes(ds_trie_t *trie) {
  ds_trie_node_t *root = trie->root;
  ds_trie_node_t *node = trie_post_first(trie->store.next, root);
  ds_trie_node_t *pending = NULL;
  ds_trie_node_t *next;
  while (node != root && node != NULL) {
    next = trie_post_next(trie->store.next, root, node);
    trie->store.destroy(node->children);
    node->parent = pending;
    pending = node;
    node = next;
  }
  trie->store.destroy(root->children);
  while (pending != NULL) {
    next = pending->parent;
    ds_trie_free(trie, pending);
    pending = next;
  }
}

static ds_status_t trie_new_node(ds_trie_t *trie, ds_trie_node_t *parent,
                                 size_t slice, ds_trie_node_t **out) {
  ds_status_t st;
  ds_trie_node_t *node = (ds_trie_node_t *)ds_trie_alloc(trie, sizeof(*node));
  if (node == NULL) {
    return DS_ERR_ALLOC;
  }
  node->parent = parent;
  node->data_slice = slice;
  node->is_terminal = false;
  node->terminal_data = NULL;
  node->children = NULL;
  st = ds_callback_status(
      trie->store.create(trie, trie->num_splits, &node->children));
  if (st == DS_OK && node->children == NULL) {
    st = DS_ERR_CALLBACK;
  }
  if (st == DS_OK && parent != NULL) {
    st = ds_callback_status(trie->store.insert(parent->children, node));
    if (st != DS_OK) {
      trie->store.destroy(node->children);
    }
  }
  if (st != DS_OK) {
    ds_trie_free(trie, node);
    return st;
  }
  *out = node;
  return DS_OK;
}

/* Copy the nodes below src under dst (whose store is empty), in pre-order
 * and without recursion, sharing their data. On failure the caller frees
 * the partial copy. */
static ds_status_t trie_copy_below(ds_trie_t *trie, ds_trie_next_fn next,
                                   const ds_trie_node_t *src,
                                   ds_trie_node_t *dst) {
  const ds_trie_node_t *from = src;
  ds_trie_node_t *to = dst;
  ds_trie_node_t *child = next(from->children, NULL);
  for (;;) {
    if (child != NULL) {
      ds_trie_node_t *copy;
      ds_status_t st = trie_new_node(trie, to, child->data_slice, &copy);
      if (st != DS_OK) {
        return st;
      }
      copy->is_terminal = child->is_terminal;
      copy->terminal_data = child->terminal_data;
      from = child;
      to = copy;
      child = next(from->children, NULL);
    } else {
      if (from == src) {
        return DS_OK;
      }
      child = next(from->parent->children, from);
      from = from->parent;
      to = to->parent;
    }
  }
}

void *ds_trie_alloc(ds_trie_t *trie, size_t size) {
  if (trie == NULL) {
    return NULL;
  }
  return ds_context_alloc(trie->context, size);
}

void ds_trie_free(ds_trie_t *trie, void *ptr) {
  if (trie == NULL || ptr == NULL) {
    return;
  }
  ds_context_free(trie->context, ptr);
}

static ds_trie_node_t *trie_hash_search(void *store, size_t slice) {
  ds_hash_node_t *e = ds_hash_table_lookup_node(
      (ds_hash_table_t *)store, &slice, ds_hash_func_size_t,
      trie_hash_table_compare_slice);
  return e != NULL ? (ds_trie_node_t *)e->value : NULL;
}

static size_t trie_slice_hash(void *key, void *user) {
  (void)user;
  return ds_hash_func_size_t(key);
}

static int trie_slice_compare(void *a, void *b, void *user) {
  (void)user;
  return trie_hash_table_compare_slice(a, b);
}

static ds_status_t trie_hash_create(ds_trie_t *trie, size_t size, void **out) {
  ds_hash_table_config_t config;
  ds_hash_table_t *table;
  ds_status_t st;
  ds_hash_table_config_init(&config);
  config.hash = trie_slice_hash;
  config.compare = trie_slice_compare;
  config.capacity = size;
  config.context = trie->context;
  st = ds_hash_table_create_config(&config, &table);
  *out = table;
  return st;
}

static ds_status_t trie_hash_insert(void *store, ds_trie_node_t *node) {
  return ds_hash_table_insert((ds_hash_table_t *)store, &node->data_slice, node);
}

static void trie_hash_remove(void *store, ds_trie_node_t *node) {
  /* The caller holds this exact live entry. Removal cannot allocate. */
  (void)ds_hash_table_remove((ds_hash_table_t *)store, &node->data_slice);
}

static void trie_hash_destroy(void *store) {
  ds_hash_table_destroy((ds_hash_table_t *)store);
}

static size_t trie_hash_size(void *store) {
  return ((ds_hash_table_t *)store)->size;
}

static ds_trie_node_t *trie_hash_next(void *store, const ds_trie_node_t *after) {
  ds_hash_table_t *table = (ds_hash_table_t *)store;
  ds_hash_node_t *node;
  if (after == NULL) {
    node = table->last_node;
  } else {
    size_t slice = after->data_slice;
    node = ds_hash_table_lookup_node(table, &slice, ds_hash_func_size_t,
                                     trie_hash_table_compare_slice);
    if (node == NULL) {
      return NULL;
    }
    node = node->list_prev;
  }
  return node != NULL ? (ds_trie_node_t *)node->value : NULL;
}

/* Release the nodes created by a failed insertion: first is the topmost
 * one (attached under its parent), last the deepest; each created node has
 * only the next one as child. */
static void trie_unwind(ds_trie_t *trie, ds_trie_node_t *first,
                        ds_trie_node_t *last) {
  ds_trie_node_t *cur = last;
  if (first == NULL) {
    return;
  }
  for (;;) {
    ds_trie_node_t *parent = cur->parent;
    bool is_first = cur == first;
    if (parent != NULL) {
      trie->store.remove(parent->children, cur);
    }
    trie->store.destroy(cur->children);
    ds_trie_free(trie, cur);
    if (is_first) {
      return;
    }
    cur = parent;
  }
}

ds_status_t ds_trie_insert_with(ds_trie_t *trie, void *data,
                                ds_trie_slice_fn slice, void *user,
                                void **out_previous) {
  ds_trie_node_t *current_node;
  ds_trie_node_t *result;
  ds_trie_node_t *new_node;
  ds_trie_node_t *first = NULL;
  size_t current_slice;
  size_t i;
  ds_status_t status;
  bool existed;
  if (trie == NULL || slice == NULL) {
    return DS_ERR_NULL;
  }
  current_node = trie->root;

  for (i = 0;; ++i) {
    status = slice(data, i, &current_slice, user);
    if (status == DS_STOP) {
      break;
    }
    if (status != DS_OK || i == (size_t)-1) {
      trie_unwind(trie, first, current_node);
      return status < 0
                 ? status
                 : (status == DS_OK ? DS_ERR_OVERFLOW : DS_ERR_CALLBACK);
    }
    result = trie->store.search(current_node->children, current_slice);

    if (result != NULL) {
      current_node = result;
    } else {
      status = trie_new_node(trie, current_node, current_slice, &new_node);
      if (status != DS_OK) {
        trie_unwind(trie, first, current_node);
        return status;
      }
      if (first == NULL) {
        first = new_node;
      }
      current_node = new_node;
    }
  }

  existed = current_node->is_terminal;
  if (out_previous != NULL) {
    *out_previous = existed ? current_node->terminal_data : NULL;
  }
  current_node->is_terminal = true;
  current_node->terminal_data = data;
  return existed ? DS_EXISTS : DS_OK;
}

typedef struct trie_direct_slices {
  size_t (*get)(void *, size_t);
  bool (*has)(void *, size_t);
} trie_direct_slices_t;
static ds_status_t trie_slice_direct(void *data, size_t index, size_t *slice,
                                     void *user) {
  trie_direct_slices_t *policy = (trie_direct_slices_t *)user;
  if (!policy->has(data, index)) {
    return DS_STOP;
  }
  *slice = policy->get(data, index);
  return DS_OK;
}
ds_trie_node_t *ds_trie_search(ds_trie_t *trie, void *data,
                               size_t (*get_slice)(void *, size_t),
                               bool (*has_slice)(void *, size_t)) {
  trie_direct_slices_t policy;
  ds_trie_node_t *out = NULL;
  if (get_slice == NULL || has_slice == NULL) {
    return NULL;
  }
  policy.get = get_slice;
  policy.has = has_slice;
  (void)ds_trie_get_with(trie, data, trie_slice_direct, &policy, &out);
  return out;
}

/* A prefix may remain as a branch after its payload has been removed. */
static void trie_prune(ds_trie_t *trie, ds_trie_node_t *node) {
  node->is_terminal = false;
  node->terminal_data = NULL;
  while (node != trie->root && !node->is_terminal &&
         trie->store.get_size(node->children) == 0) {
    ds_trie_node_t *parent = node->parent;
    trie->store.remove(parent->children, node);
    trie->store.destroy(node->children);
    ds_trie_free(trie, node);
    node = parent;
  }
}

ds_status_t ds_trie_destroy_node(ds_trie_t *trie, ds_trie_node_t *node,
                                 void (*destroy)(ds_trie_t *, ds_trie_node_t *,
                                                 va_list *)) {
  ds_trie_node_t *root;
  if (trie == NULL || node == NULL) {
    return DS_ERR_NULL;
  }
  root = node;
  while (root->parent != NULL) {
    root = root->parent;
  }
  if (root != trie->root || !node->is_terminal) {
    return DS_NOT_FOUND;
  }
  if (destroy != NULL) {
    destroy(trie, node, NULL);
  }
  trie_prune(trie, node);
  return DS_OK;
}

ds_status_t ds_trie_delete_node(ds_trie_t *trie, ds_trie_node_t *node) {
  return ds_trie_destroy_node(trie, node, NULL);
}

void ds_trie_destroy_trie(ds_trie_t *trie,
                          void (*destroy)(ds_trie_t *, ds_trie_node_t *,
                                          va_list *)) {
  if (trie == NULL) {
    return;
  }
  if (destroy != NULL) {
    ds_trie_walk(trie, trie->root, trie->store.next, destroy, NULL);
    destroy(trie, trie->root, NULL);
  }
  trie_free_nodes(trie);
  ds_trie_free(trie, trie->root);
  ds_trie_free(trie, trie);
}

void ds_trie_apply(ds_trie_t *trie, ds_trie_node_t *node,
                   void (*f)(ds_trie_t *, ds_trie_node_t *, va_list *), ...) {
  va_list args;
  if (trie == NULL) {
    return;
  }
  va_start(args, f);
  ds_trie_walk(trie, node, trie->store.next, f, &args);
  va_end(args);
}

static const ds_trie_store_ops_t ds_trie_hash_ops = {
    trie_hash_search, trie_hash_create, trie_hash_insert, trie_hash_remove,
    trie_hash_destroy, trie_hash_size, trie_hash_next};

const ds_trie_store_ops_t *ds_trie_hash_store_ops(void) {
  return &ds_trie_hash_ops;
}

void ds_trie_config_init(ds_trie_config_t *config) {
  if (config == NULL) {
    return;
  }
  config->num_splits = 256U;
  config->store_ops = NULL;
  config->context = NULL;
}

ds_trie_t *ds_trie_create_hash(size_t num_splits, ds_context_t *context) {
  ds_trie_config_t config;
  ds_trie_t *out;
  ds_trie_config_init(&config);
  config.num_splits = num_splits;
  config.context = context;
  config.store_ops = ds_trie_hash_store_ops();
  return ds_trie_create_config(&config, &out) == DS_OK ? out : NULL;
}

ds_status_t ds_trie_insert(ds_trie_t *trie, void *data,
                           size_t (*get_slice)(void *, size_t),
                           bool (*has_slice)(void *, size_t)) {
  trie_direct_slices_t policy;
  if (trie == NULL || get_slice == NULL || has_slice == NULL) {
    return DS_CONTEXT_ERROR(trie != NULL ? trie->context : NULL, DS_ERR_NULL,
                            "ds.trie/null_argument", "trie",
                            "trie insert received NULL argument");
  }
  policy.get = get_slice;
  policy.has = has_slice;
  return ds_trie_insert_with(trie, data, trie_slice_direct, &policy, NULL);
}

ds_status_t ds_trie_get(ds_trie_t *trie, void *data,
                        size_t (*get_slice)(void *, size_t),
                        bool (*has_slice)(void *, size_t),
                        ds_trie_node_t **out_node) {
  trie_direct_slices_t policy;
  if (out_node != NULL) {
    *out_node = NULL;
  }
  if (trie == NULL || get_slice == NULL || has_slice == NULL ||
      out_node == NULL) {
    return DS_CONTEXT_ERROR(trie != NULL ? trie->context : NULL, DS_ERR_NULL,
                            "ds.trie/null_argument", "trie",
                            "trie get received NULL argument");
  }
  policy.get = get_slice;
  policy.has = has_slice;
  return ds_trie_get_with(trie, data, trie_slice_direct, &policy, out_node);
}

ds_status_t ds_trie_remove(ds_trie_t *trie, void *data,
                           size_t (*get_slice)(void *, size_t),
                           bool (*has_slice)(void *, size_t)) {
  ds_trie_node_t *node;
  ds_status_t status;
  status = ds_trie_get(trie, data, get_slice, has_slice, &node);
  if (status != DS_OK) {
    return status;
  }
  trie_prune(trie, node);
  return DS_OK;
}

void ds_trie_destroy(ds_trie_t *trie) {
  if (trie == NULL) {
    return;
  }
  ds_trie_destroy_trie(trie, NULL);
}

ds_status_t ds_trie_create_config(const ds_trie_config_t *config,
                                  ds_trie_t **out) {
  ds_status_t alloc_status;
  ds_trie_t *trie;
  ds_status_t st;
  const ds_trie_store_ops_t *ops;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (config == NULL) {
    return DS_ERR_NULL;
  }
  ops = config->store_ops != NULL ? config->store_ops : ds_trie_hash_store_ops();
  if (ops->search == NULL || ops->create == NULL || ops->insert == NULL ||
      ops->remove == NULL || ops->destroy == NULL || ops->get_size == NULL ||
      ops->next == NULL) {
    return DS_ERR_INVALID;
  }
  if (ds_context_check_allocator(config->context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  trie = (ds_trie_t *)ds_request_array(
      &alloc_status, config->context, sizeof(*trie), 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  trie->context = config->context != NULL ? config->context : ds_default_context();
  trie->num_splits = config->num_splits;
  trie->store = *ops;
  trie->root = NULL;
  st = trie_new_node(trie, NULL, 0, &trie->root);
  if (st != DS_OK) {
    ds_trie_free(trie, trie);
    return st;
  }
  *out = trie;
  return DS_OK;
}

ds_status_t ds_trie_get_with(ds_trie_t *trie, void *data,
                             ds_trie_slice_fn slice, void *user,
                             ds_trie_node_t **out) {
  ds_trie_node_t *node;
  size_t index, part;
  ds_status_t status;
  if (trie == NULL || slice == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  node = trie->root;
  for (index = 0;; ++index) {
    status = slice(data, index, &part, user);
    if (status == DS_STOP) {
      break;
    }
    if (status != DS_OK) {
      return status < 0 ? status : DS_ERR_CALLBACK;
    }
    if (index == (size_t)-1) {
      return DS_ERR_OVERFLOW;
    }
    node = trie->store.search(node->children, part);
    if (node == NULL) {
      return DS_NOT_FOUND;
    }
  }
  if (!node->is_terminal) {
    return DS_NOT_FOUND;
  }
  *out = node;
  return DS_OK;
}
ds_status_t ds_trie_remove_with(ds_trie_t *trie, void *data,
                                ds_trie_slice_fn slice, void *user,
                                void **out_data) {
  ds_trie_node_t *node;
  ds_status_t status = ds_trie_get_with(trie, data, slice, user, &node);
  if (status != DS_OK) {
    return status;
  }
  if (out_data != NULL) {
    *out_data = node->terminal_data;
  }
  trie_prune(trie, node);
  return DS_OK;
}
ds_status_t ds_trie_walk_with(ds_trie_t *trie, ds_trie_node_t *top,
                              bool postorder, ds_trie_visit_fn visit,
                              void *user) {
  ds_trie_node_t *node;
  ds_status_t status;
  if (trie == NULL || top == NULL || visit == NULL) {
    return DS_ERR_NULL;
  }
  node = postorder ? trie_post_first(trie->store.next, top) : top;
  while (node != NULL) {
    status = visit(trie, node, user);
    if (status != DS_OK) {
      return status;
    }
    if (postorder) {
      if (node == top) {
        break;
      }
      node = trie_post_next(trie->store.next, top, node);
      if (node == NULL) {
        node = top;
      }
    } else {
      node = trie_pre_next(trie->store.next, top, node);
    }
  }
  return DS_OK;
}
ds_status_t ds_trie_destroy_with(ds_trie_t *trie,
                                 ds_trie_data_destroy_fn destroy, void *user) {
  ds_trie_node_t *node;
  if (trie == NULL) {
    return DS_OK;
  }
  if (destroy != NULL) {
    for (node = trie->root; node != NULL;
         node = trie_pre_next(trie->store.next, trie->root, node)) {
      if (node->is_terminal) {
        destroy(node->terminal_data, user);
      }
    }
  }
  ds_trie_destroy(trie);
  return DS_OK;
}
ds_status_t ds_trie_clone_with(ds_trie_t *trie, ds_trie_clone_fn clone,
                               ds_trie_data_destroy_fn destroy, void *user,
                               const ds_trie_config_t *config,
                               ds_trie_t **out) {
  ds_trie_config_t inherited;
  ds_trie_t *copy;
  ds_trie_node_t *node, *done;
  void *data;
  ds_status_t status;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (trie == NULL) {
    return DS_ERR_NULL;
  }
  if ((clone == NULL) != (destroy == NULL)) {
    return DS_ERR_INVALID;
  }
  if (config == NULL) {
    ds_trie_config_init(&inherited);
    inherited.num_splits = trie->num_splits;
    inherited.context = trie->context;
    inherited.store_ops = &trie->store;
    config = &inherited;
  }
  status = ds_trie_create_config(config, &copy);
  if (status != DS_OK) {
    return status;
  }
  copy->root->data_slice = trie->root->data_slice;
  copy->root->is_terminal = trie->root->is_terminal;
  copy->root->terminal_data = trie->root->terminal_data;
  status = trie_copy_below(copy, trie->store.next, trie->root, copy->root);
  if (status != DS_OK) {
    ds_trie_destroy(copy);
    return status;
  }
  if (clone != NULL) {
    for (node = copy->root; node != NULL;
         node = trie_pre_next(copy->store.next, copy->root, node)) {
      if (!node->is_terminal) {
        continue;
      }
      data = NULL;
      status = clone(node->terminal_data, &data, user);
      if (status != DS_OK) {
        for (done = copy->root; done != node;
             done = trie_pre_next(copy->store.next, copy->root, done)) {
          if (done->is_terminal) {
            destroy(done->terminal_data, user);
          }
        }
        ds_trie_destroy(copy);
        return status < 0 ? status : DS_ERR_CALLBACK;
      }
      node->terminal_data = data;
    }
  }
  *out = copy;
  return DS_OK;
}


ds_status_t ds_trie_clone(ds_trie_t *trie, ds_trie_clone_fn clone,
                          ds_trie_data_destroy_fn destroy, void *user,
                          ds_trie_t **out) {
  return ds_trie_clone_with(trie, clone, destroy, user, NULL, out);
}
