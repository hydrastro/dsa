#include "core/requests.h"
#include "core/callback.h"
#include "core/reset.h"
#include <dsa/core/platform.h>
#include <dsa/structures/hash_table.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* The table may contain primes beyond SIZE_MAX on a narrow host.
 * Check representability before choosing one. */
static const unsigned long prime_capacities[] = {
    5UL, 11UL, 23UL, 47UL, 97UL, 197UL, 397UL, 797UL, 1597UL, 3203UL, 6421UL,
    12853UL, 25717UL, 51437UL, 102877UL, 205759UL, 411527UL, 823117UL,
    1646237UL, 3292489UL, 6584983UL, 13169977UL, 26339969UL, 52679969UL,
    105359939UL, 210719881UL, 421439783UL, 842879579UL, 1685759167UL,
    3371518343UL,
#if DS_ULONG_AT_LEAST_64
    6743036717UL, 13486073473UL, 26972146961UL, 53944293929UL, 107888587883UL,
    215777175787UL, 431554351609UL, 863108703229UL, 1726217406467UL,
    3452434812973UL, 6904869625999UL, 13809739252051UL, 27619478504183UL,
    55238957008387UL, 110477914016779UL, 220955828033581UL, 441911656067171UL,
    883823312134381UL, 1767646624268779UL, 3535293248537579UL,
    7070586497075177UL, 14141172994150357UL, 28282345988300791UL,
    56564691976601587UL, 113129383953203213UL, 226258767906406483UL,
    452517535812813007UL, 905035071625626043UL, 1810070143251252131UL,
    3620140286502504283UL, 7240280573005008577UL
#endif
};

static size_t hash_table_prime_capacity_at_least(size_t capacity) {
  size_t i;
  for (i = 0; i < sizeof(prime_capacities) / sizeof(prime_capacities[0]);
       i++) {
    if (prime_capacities[i] >= capacity) {
      size_t prime = (size_t)prime_capacities[i];
      if ((unsigned long)prime != prime_capacities[i]) {
        break;
      }
      return prime;
    }
  }
  return capacity;
}

static bool hash_table_uses_probing(ds_hash_table_mode_t mode) {
  return mode == DS_HASH_LINEAR_PROBING || mode == DS_HASH_QUADRATIC_PROBING ||
         mode == DS_HASH_CUSTOM_PROBING;
}

static void *ht_alloc(ds_hash_table_t *table, size_t size) {
  return ds_context_alloc(table->context, size);
}

static void ht_free(ds_hash_table_t *table, void *ptr) {
  ds_context_free(table->context, ptr);
}

void *ds_hash_table_alloc(ds_hash_table_t *table, size_t size) {
  return table == NULL ? NULL : ht_alloc(table, size);
}

void ds_hash_table_free(ds_hash_table_t *table, void *ptr) {
  if (table != NULL && ptr != NULL) {
    ht_free(table, ptr);
  }
}

/* The i-th slot of key's probe sequence: the probing function for the
 * first `capacity` steps, then a linear sweep, so 2 * capacity steps
 * visit every slot whatever the probing function does. */
static size_t ht_probe(const ds_hash_table_t *table, size_t base, size_t i) {
  if (i < table->capacity) {
    return table->probing_func(base, i, table->capacity) % table->capacity;
  }
  return (base + (i - table->capacity)) % table->capacity;
}

#define HT_NONE ((size_t) - 1)

/* Probe for key: the matching slot or HT_NONE; *insert_at (optional) gets
 * where to insert it: the first tombstone before the first empty slot,
 * else that empty slot. Comparison by the direct callback when given,
 * else by the configured one. */
static int hash_table_config_compare(ds_hash_table_t *table, void *a, void *b);
static size_t ht_find_slot(ds_hash_table_t *table, size_t base, void *key,
                           int (*compare)(void *, void *), size_t *insert_at) {
  size_t i;
  size_t limit = 2 * table->capacity;
  size_t tomb = HT_NONE;
  size_t empty = HT_NONE;
  for (i = 0; i < limit; i++) {
    size_t idx = ht_probe(table, base, i);
    void *k = table->store.entries[idx].key;
    if (k == table->nil) {
      empty = idx;
      break;
    }
    if (k == table->tombstone) {
      if (tomb == HT_NONE) {
        tomb = idx;
      }
    } else if ((compare != NULL
                    ? compare(k, key)
                    : hash_table_config_compare(table, k, key)) == 0) {
      return idx;
    }
  }
  if (insert_at != NULL) {
    *insert_at = tomb != HT_NONE ? tomb : empty;
  }
  return HT_NONE;
}

/* rebuild needed before inserting one more entry, and to which capacity */
static size_t ht_rebuild_capacity(const ds_hash_table_t *table) {
  double cap = (double)table->capacity;
  double live = (double)(table->size + 1);
  double used = live + (double)table->deleted;
  if (used / cap <= DS_HASH_TABLE_RESIZE_FACTOR) {
    return 0;
  }
  /* mostly tombstones: purge at the same capacity */
  if (live / cap <= DS_HASH_TABLE_RESIZE_FACTOR / 2.0) {
    return table->capacity;
  }
  return ds_hash_next_prime_capacity(table->capacity);
}

static void hash_table_link_node(ds_hash_table_t *table,
                                 ds_hash_node_t *node) {
  node->list_next = NULL;
  node->list_prev = table->last_node;
  if (table->last_node != NULL) {
    table->last_node->list_next = node;
  }
  table->last_node = node;
}

static void hash_table_unlink_node(ds_hash_table_t *table,
                                   ds_hash_node_t *node) {
  if (table->last_node == node) {
    table->last_node = node->list_prev;
  }
  if (node->list_prev != NULL) {
    node->list_prev->list_next = node->list_next;
  }
  if (node->list_next != NULL) {
    node->list_next->list_prev = node->list_prev;
  }
  node->list_next = NULL;
  node->list_prev = NULL;
}

/* The oldest entry: the list runs from it to last_node. */
static ds_hash_node_t *hash_table_first_node(const ds_hash_table_t *table) {
  ds_hash_node_t *node = table->last_node;
  while (node != NULL && node->list_prev != NULL) {
    node = node->list_prev;
  }
  return node;
}

static ds_status_t hash_table_list_bucket_create(ds_hash_table_t *table,
                                                  void **out) {
  (void)table;
  *out = NULL;
  return DS_OK;
}

static int hash_table_compare_keys(ds_hash_table_t *table, void *a, void *b,
                                   int (*compare)(void *, void *)) {
  if (compare != NULL) {
    return compare(a, b);
  }
  if (table != NULL && table->config_compare != NULL) {
    return table->config_compare(a, b, table->config_user);
  }
  return a == b ? 0 : 1;
}

static ds_hash_node_t *
hash_table_list_bucket_search(ds_hash_table_t *table, void *bucket, void *key,
                              int (*compare)(void *, void *)) {
  ds_hash_node_t *current;
  (void)table;
  current = (ds_hash_node_t *)bucket;
  while (current != NULL) {
    if (hash_table_compare_keys(table, current->key, key, compare) == 0) {
      return current;
    }
    current = current->next;
  }
  return NULL;
}

static ds_status_t hash_table_list_bucket_insert(ds_hash_table_t *table,
                                          void **bucket, ds_hash_node_t *node,
                                          int (*compare)(void *, void *)) {
  (void)table;
  (void)compare;
  node->next = (ds_hash_node_t *)*bucket;
  *bucket = node;
  return DS_OK;
}

static ds_hash_node_t *
hash_table_list_bucket_remove(ds_hash_table_t *table, void **bucket, void *key,
                              int (*compare)(void *, void *)) {
  ds_hash_node_t *current;
  ds_hash_node_t *prev;
  (void)table;
  current = (ds_hash_node_t *)*bucket;
  prev = NULL;
  while (current != NULL) {
    if (hash_table_compare_keys(table, current->key, key, compare) == 0) {
      if (prev == NULL) {
        *bucket = current->next;
      } else {
        prev->next = current->next;
      }
      current->next = NULL;
      return current;
    }
    prev = current;
    current = current->next;
  }
  return NULL;
}

static void hash_table_list_bucket_destroy(ds_hash_table_t *table,
                                           void *bucket,
                                           void (*destroy)(ds_hash_node_t *)) {
  ds_hash_node_t *current;
  ds_hash_node_t *next;
  current = (ds_hash_node_t *)bucket;
  while (current != NULL) {
    next = current->next;
    if (destroy != NULL) {
      destroy(current);
    }
    ht_free(table, current);
    current = next;
  }
}

static const ds_hash_bucket_store_t hash_table_list_bucket_store = {
    hash_table_list_bucket_create,  hash_table_list_bucket_search,
    hash_table_list_bucket_insert,  hash_table_list_bucket_remove,
    hash_table_list_bucket_destroy};

static ds_status_t hash_table_create_buckets(ds_hash_table_t *table) {
  size_t i;
  void *storage;
  ds_status_t st = ds_context_try_alloc(table->context, table->capacity,
                                        sizeof(void *), &storage);
  if (st != DS_OK) {
    return st;
  }
  table->store.buckets = (void **)storage;
  for (i = 0; i < table->capacity; i++) {
    st = ds_callback_status(
        table->bucket_store.create(table, &table->store.buckets[i]));
    if (st != DS_OK) {
      while (i != 0) {
        --i;
        table->bucket_store.destroy(table, table->store.buckets[i], NULL);
      }
      ht_free(table, table->store.buckets);
      return st;
    }
  }
  return DS_OK;
}

static bool hash_table_create_entries(ds_hash_table_t *table) {
  size_t i;
  if (table->capacity > (size_t)-1 / 2 / sizeof(ds_hash_node_t)) {
    return false;
  }
  table->store.entries = (ds_hash_node_t *)ht_alloc(
      table, table->capacity * sizeof(ds_hash_node_t));
  if (table->store.entries == NULL) {
    return false;
  }
  DS_RESET_ARRAY(ds_hash_node_t, table->store.entries, table->capacity);
  for (i = 0; i < table->capacity; i++) {
    table->store.entries[i].key = table->nil;
  }
  return true;
}

static void hash_table_destroy_store(ds_hash_table_t *table,
                                     void (*destroy)(ds_hash_node_t *)) {
  size_t i;
  if (table->mode == DS_HASH_CHAINING) {
    for (i = 0; i < table->capacity; i++) {
      table->bucket_store.destroy(table, table->store.buckets[i], destroy);
    }
    ht_free(table, table->store.buckets);
  } else if (hash_table_uses_probing(table->mode)) {
    for (i = 0; i < table->capacity; i++) {
      if (table->store.entries[i].key != table->nil &&
          table->store.entries[i].key != table->tombstone) {
        if (destroy != NULL) {
          destroy(&table->store.entries[i]);
        }
      }
    }
    ht_free(table, table->store.entries);
  }
}

static ds_status_t ht_create(const ds_hash_table_config_t *config,
                             ds_hash_table_t **out) {
  ds_status_t alloc_status;
  ds_hash_table_t *table;
  const ds_hash_bucket_store_t *store = config->bucket_store;
  ds_hash_table_mode_t mode = config->mode;
  size_t capacity = hash_table_prime_capacity_at_least(config->capacity);
  ds_status_t st = DS_ERR_ALLOC;
  *out = NULL;
  if (mode == DS_HASH_CHAINING) {
    if (store == NULL) {
      store = &hash_table_list_bucket_store;
    }
    if (store->create == NULL || store->destroy == NULL ||
        store->insert == NULL || store->remove == NULL ||
        store->search == NULL) {
      return DS_ERR_INVALID;
    }
    if (capacity > (size_t)-1 / sizeof(void *)) {
      return DS_ERR_OVERFLOW;
    }
  } else if (!hash_table_uses_probing(mode)) {
    return DS_ERR_INVALID;
  } else if (capacity > (size_t)-1 / 2 / sizeof(ds_hash_node_t)) {
    return DS_ERR_OVERFLOW;
  }
  if (ds_context_check_allocator(config->context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  table = (ds_hash_table_t *)ds_request_array(
      &alloc_status, config->context, sizeof(*table), 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  DS_RESET_OBJECT(ds_hash_table_t, *table);
  table->context = config->context != NULL ? config->context : ds_default_context();
  table->capacity = capacity;
  table->mode = mode;
  if (mode == DS_HASH_CHAINING) {
    table->bucket_store = *store;
  }
  table->probing_func = config->probing_func;
  if (table->probing_func == NULL && mode != DS_HASH_CHAINING) {
    table->probing_func = mode == DS_HASH_QUADRATIC_PROBING
                              ? ds_hash_quadratic_probing : ds_hash_linear_probing;
  }
  table->config_hash = config->hash;
  table->config_compare = config->compare;
  table->config_clone_key = config->clone_key;
  table->config_clone_value = config->clone_value;
  table->config_clone_key_ex = config->clone_key_ex;
  table->config_clone_value_ex = config->clone_value_ex;
  table->config_destroy_key = config->destroy_key;
  table->config_destroy_value = config->destroy_value;
  table->config_user = config->user;
  table->nil = ht_alloc(table, sizeof(void *));
  table->tombstone = ht_alloc(table, sizeof(void *));
  if (table->nil != NULL && table->tombstone != NULL) {
    if (mode == DS_HASH_CHAINING) {
      st = hash_table_create_buckets(table);
    } else if (hash_table_create_entries(table)) {
      st = DS_OK;
    }
  }
  if (st != DS_OK) {
    ht_free(table, table->nil);
    ht_free(table, table->tombstone);
    ht_free(table, table);
    return st;
  }
  *out = table;
  return DS_OK;
}

static void ht_config(const ds_hash_table_t *table, ds_hash_table_config_t *c) {
  c->capacity = table->capacity;
  c->mode = table->mode;
  c->probing_func = table->probing_func;
  c->bucket_store = &table->bucket_store;
  c->hash = table->config_hash;
  c->compare = table->config_compare;
  c->clone_key = table->config_clone_key;
  c->clone_value = table->config_clone_value;
  c->clone_key_ex = table->config_clone_key_ex;
  c->clone_value_ex = table->config_clone_value_ex;
  c->destroy_key = table->config_destroy_key;
  c->destroy_value = table->config_destroy_value;
  c->user = table->config_user;
  c->context = table->context;
}

size_t ds_hash_quadratic_probing(size_t base_index, size_t iteration,
                                 size_t capacity) {
  const size_t c1 = 1;
  const size_t c2 = 1;
  return (base_index + c1 * iteration + c2 * iteration * iteration) % capacity;
}

size_t ds_hash_linear_probing(size_t base_index, size_t iteration,
                              size_t capacity) {
  return (base_index + iteration) % capacity;
}

size_t ds_hash_func_string_djb2(void *key) {
  char *str;
  size_t hash;
  size_t c;
  str = (char *)key;
  hash = 5381;
  while ((c = (size_t)*str++) != 0) {
    hash = ((hash << 5) + hash) + c;
  }
  return hash;
}

size_t ds_hash_func_int(void *key) {
  unsigned long n = (unsigned int)*(int *)key;
  n = (((n >> 16) ^ n) * 0x45d9f3bUL) & UINT_MAX;
  n = (((n >> 16) ^ n) * 0x45d9f3bUL) & UINT_MAX;
  return (size_t)((n >> 16) ^ n);
}

size_t ds_hash_func_size_t(void *key) {
  size_t n = *(const size_t *)key;
  /* Promote shifts to at least unsigned long, including on narrow hosts.
   * Reduce back to the key width after each mixing step. */
  n = (size_t)(~(n + 0UL) + ((n + 0UL) << 21));
  n = (size_t)(n ^ ((n + 0UL) >> 24));
  n = (size_t)((n + 0UL) * 265UL);
  n = (size_t)(n ^ ((n + 0UL) >> 14));
  n = (size_t)((n + 0UL) * 21UL);
  n = (size_t)(n ^ ((n + 0UL) >> 28));
  return (size_t)(n + ((n + 0UL) << 31));
}

size_t ds_hash_func_pointer(void *key) { return (size_t)key; }

size_t ds_hash_func_double(void *key) {
  double num;
  size_t hash;
  unsigned char *bytes;
  size_t i;
  num = *(double *)key;
  if (!(num < 0.0) && !(num > 0.0)) {
    num = 0.0; /* +0.0 and -0.0 compare equal: hash them alike (NaN too) */
  }
  hash = 0;
  bytes = (unsigned char *)&num;
  for (i = 0; i < sizeof(double); i++) {
    hash = (hash * 31) + bytes[i];
  }
  return hash;
}

size_t ds_hash_func_default(void *key) { return (size_t)key; }

ds_hash_node_t *ds_hash_node_create(ds_hash_table_t *table, void *key,
                                    void *value) {
  ds_hash_node_t *node;
  node = (ds_hash_node_t *)ht_alloc(table, sizeof(ds_hash_node_t));
  if (node == NULL) {
    return NULL;
  }
  node->key = key;
  node->value = value;
  node->next = NULL;
  node->list_next = NULL;
  node->list_prev = NULL;
  return node;
}

size_t ds_hash_next_prime_capacity(size_t current_capacity) {
  size_t i;
  for (i = 0; i < sizeof(prime_capacities) / sizeof(prime_capacities[0]);
       i++) {
    if (prime_capacities[i] > current_capacity) {
      size_t prime = (size_t)prime_capacities[i];
      if ((unsigned long)prime != prime_capacities[i]) {
        break;
      }
      return prime;
    }
  }
  return current_capacity > (size_t)-1 / 2 ? (size_t)-1 : current_capacity * 2;
}

const ds_hash_bucket_store_t *ds_hash_table_linked_list_bucket_store(void) {
  return &hash_table_list_bucket_store;
}

static ds_hash_table_t *ht_direct(const ds_hash_table_config_t *config) {
  ds_hash_table_t *table;
  ds_status_t st;
  if (config == NULL) {
    return NULL;
  }
  st = ht_create(config, &table);
  if (st != DS_OK) {
    DS_CONTEXT_ERROR(config->context, st, "ds.hash_table/create_failed",
                     "hash_table", "Could not create hash table");
  }
  return table;
}

ds_hash_table_t *ds_hash_table_create(size_t capacity,
                                      ds_hash_table_mode_t mode,
                                      ds_hash_probing_func_t probing_func,
                                      ds_context_t *context) {
  ds_hash_table_config_t config;
  ds_hash_table_config_init(&config);
  config.capacity = capacity;
  config.mode = mode;
  config.probing_func = probing_func;
  config.context = context;
  return ht_direct(&config);
}

ds_hash_table_t *
ds_hash_table_create_chain(size_t capacity,
                           const ds_hash_bucket_store_t *bucket_store,
                           ds_context_t *context) {
  ds_hash_table_config_t config;
  ds_hash_table_config_init(&config);
  config.mode = DS_HASH_CHAINING;
  config.capacity = capacity;
  config.bucket_store = bucket_store;
  config.context = context;
  return ht_direct(&config);
}

ds_hash_node_t *ds_hash_table_lookup_node(ds_hash_table_t *table, void *key,
                                          size_t (*hash_func)(void *),
                                          int (*compare)(void *, void *)) {
  size_t base_index;
  size_t index;
  if (table == NULL || hash_func == NULL || table->capacity == 0) {
    return NULL;
  }
  base_index = hash_func(key) % table->capacity;
  if (table->mode == DS_HASH_CHAINING) {
    return table->bucket_store.search(table, table->store.buckets[base_index],
                                       key, compare);
  }
  if (hash_table_uses_probing(table->mode)) {
    index = ht_find_slot(table, base_index, key, compare, NULL);
    if (index != HT_NONE) {
      return &table->store.entries[index];
    }
  }
  return NULL;
}

void *ds_hash_table_lookup(ds_hash_table_t *table, void *key,
                           size_t (*hash_func)(void *),
                           int (*compare)(void *, void *)) {
  ds_hash_node_t *node;
  node = ds_hash_table_lookup_node(table, key, hash_func, compare);
  if (table == NULL) {
    return NULL;
  }
  return node != NULL ? node->value : table->nil;
}

ds_status_t ds_hash_table_remove_with(ds_hash_table_t *table, void *key,
                                      size_t (*hash_func)(void *),
                                      int (*compare)(void *, void *),
                                      void (*destroy)(ds_hash_node_t *)) {
  size_t base_index;
  size_t index;
  ds_hash_node_t *current;
  if (table == NULL || hash_func == NULL) {
    return DS_ERR_NULL;
  }
  base_index = hash_func(key) % table->capacity;
  index = base_index;

  if (table->mode == DS_HASH_CHAINING) {
    current = table->bucket_store.remove(table, &table->store.buckets[index],
                                          key, compare);
    if (current != NULL) {
      hash_table_unlink_node(table, current);
      table->size--;
      if (destroy != NULL) {
        destroy(current);
      }
      ht_free(table, current);
      return DS_OK;
    }
  } else if (hash_table_uses_probing(table->mode)) {
    index = ht_find_slot(table, base_index, key, compare, NULL);
    if (index != HT_NONE) {
      if (destroy != NULL) {
        destroy(&table->store.entries[index]);
      }
      hash_table_unlink_node(table, &table->store.entries[index]);
      table->store.entries[index].key = table->tombstone;
      table->store.entries[index].value = NULL;
      table->store.entries[index].next = NULL;
      table->size--;
      table->deleted++;
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

void ds_hash_table_for_each(ds_hash_table_t *table,
                            void (*callback)(ds_hash_node_t *, void *),
                            void *args) {
  ds_hash_node_t *current;
  ds_hash_node_t *prev;
  current = table->last_node;
  while (current != NULL) {
    prev = current->list_prev;
    callback(current, args);
    current = prev;
  }
}

bool ds_hash_table_is_empty(ds_hash_table_t *table) {
  return table->size == 0;
}

void ds_hash_table_destroy_with(ds_hash_table_t *table,
                                void (*destroy)(ds_hash_node_t *)) {
  if (table == NULL) {
    return;
  }
  hash_table_destroy_store(table, destroy);
  ht_free(table, table->nil);
  ht_free(table, table->tombstone);
  ht_free(table, table);
}

static size_t hash_table_config_hash(ds_hash_table_t *table, void *key) {
  if (table->config_hash != NULL) {
    return table->config_hash(key, table->config_user);
  }
  return ds_hash_func_pointer((void *)key);
}

static int hash_table_config_compare(ds_hash_table_t *table, void *a,
                                     void *b) {
  if (table->config_compare != NULL) {
    return table->config_compare(a, b, table->config_user);
  }
  return a == b ? 0 : 1;
}

static void hash_table_config_destroy_node(ds_hash_table_t *table,
                                           ds_hash_node_t *node) {
  if (node == NULL) {
    return;
  }
  if (table->config_destroy_key != NULL && node->key != table->nil &&
      node->key != table->tombstone) {
    table->config_destroy_key(node->key, table->config_user);
  }
  if (table->config_destroy_value != NULL && node->value != NULL) {
    table->config_destroy_value(node->value, table->config_user);
  }
}

void ds_hash_table_config_init(ds_hash_table_config_t *config) {
  if (config == NULL) {
    return;
  }
  config->capacity = 17U;
  config->mode = DS_HASH_CHAINING;
  config->probing_func = NULL;
  config->bucket_store = NULL;
  config->hash = NULL;
  config->compare = NULL;
  config->clone_key = NULL;
  config->clone_value = NULL;
  config->clone_key_ex = NULL;
  config->clone_value_ex = NULL;
  config->destroy_key = NULL;
  config->destroy_value = NULL;
  config->user = NULL;
  config->context = NULL;
}

/* Place a known absent key. Commit the order link only after the bucket
 * accepts the node. For probing, slot is the first reusable entry. */
static ds_status_t ht_place(ds_hash_table_t *t, size_t slot, void *key,
                            void *value, int (*compare)(void *, void *)) {
  ds_hash_node_t *node;
  if (slot == HT_NONE || t->size == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  if (t->mode == DS_HASH_CHAINING) {
    ds_status_t st;
    node = ds_hash_node_create(t, key, value);
    if (node == NULL) {
      return DS_ERR_ALLOC;
    }
    st = ds_callback_status(t->bucket_store.insert(
        t, &t->store.buckets[slot], node, compare));
    if (st != DS_OK) {
      ht_free(t, node);
      return st;
    }
  } else {
    node = &t->store.entries[slot];
    if (node->key == t->tombstone) {
      --t->deleted;
    }
    node->key = key;
    node->value = value;
    node->next = NULL;
  }
  hash_table_link_node(t, node);
  ++t->size;
  return DS_OK;
}

static ds_hash_node_t *ht_locate(ds_hash_table_t *t, void *key,
                                  size_t (*hash)(void *),
                                  int (*compare)(void *, void *),
                                  size_t *slot) {
  size_t index;
  size_t h = hash != NULL ? hash(key) : hash_table_config_hash(t, key);
  *slot = h % t->capacity;
  if (t->mode == DS_HASH_CHAINING) {
    return t->bucket_store.search(t, t->store.buckets[*slot], key, compare);
  }
  index = ht_find_slot(t, *slot, key, compare, slot);
  return index == HT_NONE ? NULL : &t->store.entries[index];
}

/* Build oldest first. Stage a pending insertion with the resize so an
 * allocation or bucket failure preserves every address in the old table. */
static ds_status_t ht_rebuild(ds_hash_table_t *t, size_t capacity,
                              size_t (*hash)(void *),
                              int (*compare)(void *, void *),
                              bool adding, void *key, void *value) {
  ds_hash_table_config_t config;
  ds_hash_table_t *copy;
  ds_hash_node_t *cur;
  ds_status_t st;
  size_t slot;
  ht_config(t, &config);
  config.capacity = capacity;
  if (t->mode != DS_HASH_CHAINING &&
      hash_table_prime_capacity_at_least(capacity) < t->size) {
    return DS_ERR_RANGE;
  }
  st = ht_create(&config, &copy);
  if (st != DS_OK) {
    return st;
  }
  for (cur = hash_table_first_node(t); cur != NULL; cur = cur->list_next) {
    /* Existing keys are unique. Avoid scanning the chain on every move. */
    if (copy->mode == DS_HASH_CHAINING) {
      size_t h = hash != NULL ? hash(cur->key)
                              : hash_table_config_hash(copy, cur->key);
      slot = h % copy->capacity;
    } else if (ht_locate(copy, cur->key, hash, compare, &slot) != NULL) {
      st = DS_ERR_CALLBACK;
      break;
    }
    st = ht_place(copy, slot, cur->key, cur->value, compare);
    if (st != DS_OK) {
      break;
    }
  }
  if (st == DS_OK && adding) {
    if (ht_locate(copy, key, hash, compare, &slot) != NULL) {
      st = DS_ERR_CALLBACK;
    } else {
      st = ht_place(copy, slot, key, value, compare);
    }
  }
  if (st != DS_OK) {
    ds_hash_table_destroy_with(copy, NULL);
    return st;
  }
  hash_table_destroy_store(t, NULL);
  ht_free(t, t->nil);
  ht_free(t, t->tombstone);
  *t = *copy;
  ht_free(t, copy);
  return DS_OK;
}

ds_status_t ds_hash_table_resize(ds_hash_table_t *table, size_t capacity,
                                 size_t (*hash)(void *),
                                 int (*compare)(void *, void *)) {
  if (table == NULL || (hash == NULL && table->config_hash == NULL)) {
    return DS_ERR_NULL;
  }
  return ht_rebuild(table, capacity, hash, compare, false, NULL, NULL);
}

static ds_status_t ht_put(ds_hash_table_t *t, void *key, void *value,
                          size_t (*hash)(void *),
                          int (*compare)(void *, void *), bool take_key,
                          bool require_new) {
  size_t slot, capacity;
  ds_hash_node_t *old;
  if (key == t->nil || key == t->tombstone) {
    return DS_ERR_INVALID;
  }
  old = ht_locate(t, key, hash, compare, &slot);
  if (old != NULL) {
    if (require_new) {
      return DS_ERR_CALLBACK;
    }
    if (hash == NULL) {
      if (t->config_destroy_value != NULL && old->value != NULL &&
          old->value != value) {
        t->config_destroy_value(old->value, t->config_user);
      }
      if (take_key && t->config_destroy_key != NULL && key != old->key) {
        t->config_destroy_key(key, t->config_user);
      }
    }
    old->value = value;
    return DS_OK;
  }
  if (t->size == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  if (t->mode == DS_HASH_CHAINING) {
    capacity = (double)t->size / (double)t->capacity > DS_HASH_TABLE_RESIZE_FACTOR
                   ? ds_hash_next_prime_capacity(t->capacity) : 0;
  } else {
    capacity = ht_rebuild_capacity(t);
  }
  if (capacity != 0) {
    return ht_rebuild(t, capacity, hash, compare, true, key, value);
  }
  return ht_place(t, slot, key, value, compare);
}

ds_status_t ds_hash_table_insert_with(ds_hash_table_t *table, void *key,
                                      void *value, size_t (*hash)(void *),
                                      int (*compare)(void *, void *)) {
  if (table == NULL || hash == NULL) {
    return DS_ERR_NULL;
  }
  return ht_put(table, key, value, hash, compare, false, false);
}

static ds_status_t ds_hash_table_insert_internal(ds_hash_table_t *table,
                                                 void *key, void *value,
                                                 int take_key) {
  ds_status_t st;
  if (table == NULL) {
    return DS_CONTEXT_ERROR(NULL, DS_ERR_NULL, "ds.hash_table/null_table",
                            "hash_table", "hash table pointer is NULL");
  }
  if (table->config_hash == NULL || table->config_compare == NULL) {
    return DS_CONTEXT_ERROR(table->context, DS_ERR_INVALID,
                            "ds.hash_table/missing_callbacks", "hash_table",
                            "Configured table needs hash and compare callbacks");
  }
  st = ht_put(table, key, value, NULL, NULL, take_key != 0, false);
  if (st != DS_OK) {
    return DS_CONTEXT_ERROR(table->context, st, "ds.hash_table/insert_failed",
                            "hash_table", "Could not insert hash table entry");
  }
  return DS_OK;
}

ds_status_t ds_hash_table_insert(ds_hash_table_t *table, void *key,
                                 void *value) {
  return ds_hash_table_insert_internal(table, key, value, 0);
}

ds_status_t ds_hash_table_insert_take_key(ds_hash_table_t *table, void *key,
                                          void *value) {
  return ds_hash_table_insert_internal(table, key, value, 1);
}

ds_status_t ds_hash_table_get(ds_hash_table_t *table, void *key,
                              void **out_value) {
  size_t slot;
  ds_hash_node_t *current;

  if (out_value != NULL) {
    *out_value = NULL;
  }
  if (table == NULL || out_value == NULL) {
    return DS_CONTEXT_ERROR(table != NULL ? table->context : NULL, DS_ERR_NULL,
                            "ds.hash_table/null_argument", "hash_table",
                            "hash table or output pointer is NULL");
  }
  if (table->config_hash == NULL || table->config_compare == NULL) {
    return DS_CONTEXT_ERROR(
        table->context, DS_ERR_INVALID, "ds.hash_table/missing_callbacks",
        "hash_table",
        "configured hash table requires hash and compare callbacks");
  }

  current = ht_locate(table, key, NULL, NULL, &slot);
  if (current == NULL) {
    return DS_NOT_FOUND;
  }
  *out_value = current->value;
  return DS_OK;
}

ds_status_t ds_hash_table_contains(ds_hash_table_t *table, void *key) {
  void *value;
  return ds_hash_table_get(table, key, &value);
}

ds_status_t ds_hash_table_remove(ds_hash_table_t *table, void *key) {
  size_t base_index;
  size_t index;
  ds_hash_node_t *current;

  if (table == NULL) {
    return DS_CONTEXT_ERROR(NULL, DS_ERR_NULL, "ds.hash_table/null_table",
                            "hash_table", "hash table pointer is NULL");
  }
  if (table->config_hash == NULL || table->config_compare == NULL) {
    return DS_CONTEXT_ERROR(table->context, DS_ERR_INVALID,
                            "ds.hash_table/missing_callbacks", "hash_table",
                            "Configured table needs hash and compare callbacks");
  }
  base_index = hash_table_config_hash(table, key) % table->capacity;
  index = base_index;
  if (table->mode == DS_HASH_CHAINING) {
    current = table->bucket_store.remove(table, &table->store.buckets[index],
                                          (void *)key, NULL);
    if (current != NULL) {
      hash_table_unlink_node(table, current);
      table->size--;
      hash_table_config_destroy_node(table, current);
      ht_free(table, current);
      return DS_OK;
    }
  } else if (hash_table_uses_probing(table->mode)) {
    index = ht_find_slot(table, base_index, key, NULL, NULL);
    if (index != HT_NONE) {
      hash_table_config_destroy_node(table, &table->store.entries[index]);
      hash_table_unlink_node(table, &table->store.entries[index]);
      table->store.entries[index].key = table->tombstone;
      table->store.entries[index].value = NULL;
      table->store.entries[index].next = NULL;
      table->size--;
      table->deleted++;
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

void ds_hash_table_destroy(ds_hash_table_t *table) {
  ds_hash_node_t *current;
  ds_hash_node_t *prev;
  if (table == NULL) {
    return;
  }
  current = table->last_node;
  while (current != NULL) {
    prev = current->list_prev;
    hash_table_config_destroy_node(table, current);
    current = prev;
  }
  hash_table_destroy_store(table, NULL);
  ht_free(table, table->nil);
  ht_free(table, table->tombstone);
  ht_free(table, table);
}

static ds_status_t ht_clone_part(void *source,
                                 ds_hash_clone_checked_fn checked,
                                 ds_hash_clone_func_t direct, void *user,
                                 void **out) {
  ds_status_t status;
  *out = NULL;
  if (checked != NULL) {
    status = checked(source, out, user);
    return status <= DS_OK ? status : DS_ERR_CALLBACK;
  }
  *out = direct(source, user);
  return *out != NULL ? DS_OK : DS_ERR_CALLBACK;
}
ds_status_t ds_hash_table_clone_with(const ds_hash_table_t *table,
                                     const ds_hash_table_config_t *target,
                                     ds_hash_table_t **out) {
  ds_hash_table_t *copy;
  ds_hash_node_t *current;
  bool keys, values;
  void *key, *value;
  ds_status_t status;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (table == NULL || target == NULL) {
    return DS_ERR_NULL;
  }
  keys = target->clone_key_ex != NULL || target->clone_key != NULL;
  values = target->clone_value_ex != NULL || target->clone_value != NULL;
  if (keys != (target->destroy_key != NULL) ||
      values != (target->destroy_value != NULL)) {
    return DS_ERR_UNSUPPORTED;
  }
  status = ds_hash_table_create_config(target, &copy);
  if (status != DS_OK) {
    return status;
  }
  for (current = hash_table_first_node(table); current != NULL;
       current = current->list_next) {
    key = current->key;
    value = current->value;
    if (keys) {
      status =
          ht_clone_part(current->key, copy->config_clone_key_ex,
                        copy->config_clone_key, copy->config_user, &key);
      if (status != DS_OK) {
        ds_hash_table_destroy(copy);
        return status;
      }
    }
    if (values) {
      status =
          ht_clone_part(current->value, copy->config_clone_value_ex,
                        copy->config_clone_value, copy->config_user, &value);
      if (status != DS_OK) {
        if (keys) {
          copy->config_destroy_key(key, copy->config_user);
        }
        ds_hash_table_destroy(copy);
        return status;
      }
    }
    status = ht_put(copy, key, value, NULL, NULL, false, true);
    if (status != DS_OK) {
      if (keys) {
        copy->config_destroy_key(key, copy->config_user);
      }
      if (values && value != NULL) {
        copy->config_destroy_value(value, copy->config_user);
      }
      ds_hash_table_destroy(copy);
      return status;
    }
  }
  *out = copy;
  return DS_OK;
}

ds_status_t ds_hash_table_clone(ds_hash_table_t *table, bool borrowed,
                                ds_context_t *context, ds_hash_table_t **out) {
  ds_hash_table_config_t target;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (table == NULL) {
    return DS_ERR_NULL;
  }
  if (table->config_hash == NULL || table->config_compare == NULL) {
    return DS_ERR_UNSUPPORTED;
  }
  ht_config(table, &target);
  if (context != NULL) {
    target.context = context;
  }
  if (borrowed) {
    target.clone_key = NULL;
    target.clone_value = NULL;
    target.clone_key_ex = NULL;
    target.clone_value_ex = NULL;
    target.destroy_key = NULL;
    target.destroy_value = NULL;
  }
  return ds_hash_table_clone_with(table, &target, out);
}

static ds_status_t hash_table_step(ds_iter_t *it, bool reverse,
                                    ds_iter_item_t *item) {
  const ds_hash_node_t *node = (const ds_hash_node_t *)it->cursor.link;
  (void)reverse;
  if (node == NULL) {
    return DS_STOP;
  }
  item->key = node->key;
  item->value = node->value;
  item->node = node;
  it->cursor.link = node->list_prev;
  return DS_OK;
}

ds_status_t ds_hash_table_iter_init(const ds_hash_table_t *table,
                                    ds_iter_t *it) {
  ds_status_t st;
  if (table == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_iter_init(it, table, NULL, hash_table_step, NULL, DS_ITER_SIZED,
                    table->size);
  if (st == DS_OK) {
    it->cursor.link = table->last_node;
  }
  return st;
}

ds_status_t ds_hash_table_walk_with(ds_hash_table_t *table,
                                    ds_hash_table_visit_fn visit, void *user) {
  ds_hash_node_t *node;
  ds_status_t status;
  if (table == NULL || visit == NULL) {
    return DS_ERR_NULL;
  }
  for (node = table->last_node; node != NULL; node = node->list_prev) {
    status = visit(node, user);
    if (status != DS_OK) {
      return status;
    }
  }
  return DS_OK;
}
ds_status_t ds_hash_table_create_config(const ds_hash_table_config_t *config,
                                        ds_hash_table_t **out) {
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (config == NULL || config->hash == NULL || config->compare == NULL) {
    return DS_ERR_NULL;
  }
  return ht_create(config, out);
}
