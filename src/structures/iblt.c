#include "core/requests.h"
#include "core/layout.h"
#include <dsa/algorithms/hash.h>
#include <dsa/structures/iblt.h>
#include <string.h>

#define IB_CHECK_SEED 0x5BD1E995UL
#define IB_MAX_HASHES 8U

static unsigned long ib_murmur(const void *key, size_t length,
                               unsigned long seed, void *user) {
  (void)user;
  return ds_hash_murmur3_32(key, length, seed);
}

static unsigned long ib_hash(const ds_iblt_t *t, const void *key,
                             unsigned long seed) {
  return t->config.hash(key, t->config.key_size, seed, t->config.user);
}

static size_t ib_cell(const ds_iblt_t *t, const void *key, unsigned int j) {
  size_t per = t->cells / t->config.hashes;
  unsigned long h =
      ib_hash(t, key, t->config.seed + 0x9E3779B9UL * (unsigned long)(j + 1));
  return (size_t)j * per + (size_t)(h % per);
}

static unsigned long ib_check(const ds_iblt_t *t, const void *key) {
  return ib_hash(t, key, t->config.seed ^ IB_CHECK_SEED);
}

static unsigned char *ib_ksum(const ds_iblt_t *t, size_t c) {
  return t->key_sums + c * t->config.key_size;
}

static unsigned char *ib_vsum(const ds_iblt_t *t, size_t c) {
  return t->value_sums + c * t->config.value_size;
}

static void ib_xor(unsigned char *dst, const unsigned char *src, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    dst[i] = (unsigned char)(dst[i] ^ src[i]);
  }
}

void ds_iblt_config_init(ds_iblt_config_t *config) {
  if (config == NULL) {
    return;
  }
  config->key_size = 0;
  config->value_size = 0;
  config->cells = 0;
  config->hashes = 3;
  config->seed = 0x2545F491UL;
  config->hash = NULL;
  config->user = NULL;
  config->context = NULL;
}

typedef struct ib_layout {
  size_t cells;
  size_t counts;
  size_t hashes;
  size_t keys;
  size_t values;
  size_t bytes;
} ib_layout_t;

/* The final key and value form a scratch entry for peeling. */
static ds_status_t ib_layout(const ds_iblt_config_t *config, ib_layout_t *l) {
  size_t end = 0;
  size_t entries;
  if (config == NULL) {
    return DS_ERR_NULL;
  }
  if (config->key_size == 0 || config->cells == 0 || config->hashes < 2 ||
      config->hashes > IB_MAX_HASHES) {
    return DS_ERR_INVALID;
  }
  if (!ds_size_align(config->cells, config->hashes, &l->cells) ||
      !ds_size_add(l->cells, 1, &entries) ||
      !ds_layout_array(&end, l->cells, sizeof(long), &l->counts) ||
      !ds_layout_array(&end, l->cells, sizeof(unsigned long), &l->hashes) ||
      !ds_layout_array(&end, entries, config->key_size, &l->keys) ||
      !ds_layout_array(&end, entries, config->value_size, &l->values) ||
      !ds_size_add(end, DS_MAX_ALIGN - 1, &l->bytes)) {
    return DS_ERR_OVERFLOW;
  }
  return DS_OK;
}

size_t ds_iblt_buffer_size(const ds_iblt_config_t *config) {
  ib_layout_t layout;
  return ib_layout(config, &layout) == DS_OK ? layout.bytes : 0;
}

static void ib_setup(ds_iblt_t *t, const ds_iblt_config_t *config,
                     const ib_layout_t *l, void *block, bool fixed) {
  unsigned char *p = (unsigned char *)block;
  p += ds_ptr_padding(block, DS_MAX_ALIGN);
  t->config = *config;
  if (t->config.hash == NULL) {
    t->config.hash = ib_murmur;
  }
  t->cells = l->cells;
  t->counts = (long *)(void *)(p + l->counts);
  t->hash_sums = (unsigned long *)(void *)(p + l->hashes);
  t->key_sums = p + l->keys;
  t->value_sums = config->value_size == 0 ? NULL : p + l->values;
  t->block = block;
  t->fixed = fixed;
  ds_iblt_clear(t);
}

ds_status_t ds_iblt_init(ds_iblt_t *iblt, const ds_iblt_config_t *config) {
  ds_status_t alloc_status;
  void *block;
  ib_layout_t layout;
  ds_status_t status;
  if (iblt == NULL) {
    return DS_ERR_NULL;
  }
  status = ib_layout(config, &layout);
  if (status != DS_OK) {
    return status;
  }
  block = ds_request_array(&alloc_status, config->context, layout.bytes, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  ib_setup(iblt, config, &layout, block, false);
  return DS_OK;
}

ds_status_t ds_iblt_init_buffer(ds_iblt_t *iblt,
                                const ds_iblt_config_t *config, void *buffer,
                                size_t buffer_bytes) {
  ib_layout_t layout;
  ds_status_t status;
  if (iblt == NULL || buffer == NULL) {
    return DS_ERR_NULL;
  }
  status = ib_layout(config, &layout);
  if (status != DS_OK) {
    return status;
  }
  if (buffer_bytes < layout.bytes) {
    return DS_ERR_RANGE;
  }
  ib_setup(iblt, config, &layout, buffer, true);
  return DS_OK;
}

void ds_iblt_destroy(ds_iblt_t *iblt) {
  if (iblt != NULL && !iblt->fixed) {
    ds_context_free(iblt->config.context, iblt->block);
  }
  if (iblt != NULL) {
    iblt->block = NULL;
    iblt->cells = 0;
  }
}

void ds_iblt_clear(ds_iblt_t *iblt) {
  size_t n;
  size_t i;
  if (iblt == NULL || iblt->cells == 0) {
    return;
  }
  n = iblt->cells;
  for (i = 0; i < n; i++) {
    iblt->counts[i] = 0;
    iblt->hash_sums[i] = 0;
  }
  memset(iblt->key_sums, 0, n * iblt->config.key_size);
  if (iblt->config.value_size > 0) {
    memset(iblt->value_sums, 0, n * iblt->config.value_size);
  }
}

static ds_status_t ib_apply(ds_iblt_t *t, const void *key, const void *value,
                            long delta) {
  size_t cells[IB_MAX_HASHES];
  long counts[IB_MAX_HASHES];
  unsigned long check;
  unsigned int j;
  size_t c;
  if (t == NULL || key == NULL ||
      (t->config.value_size != 0 && value == NULL)) {
    return DS_ERR_NULL;
  }
  if (t->cells == 0) {
    return DS_ERR_STATE;
  }
  /* Each hash picks a distinct partition. Check every count before
   * publishing any change and compute each hash only once. */
  for (j = 0; j < t->config.hashes; j++) {
    cells[j] = ib_cell(t, key, j);
    if (!ds_long_add(t->counts[cells[j]], delta, &counts[j])) {
      return DS_ERR_OVERFLOW;
    }
  }
  check = ib_check(t, key);
  for (j = 0; j < t->config.hashes; j++) {
    c = cells[j];
    t->counts[c] = counts[j];
    t->hash_sums[c] ^= check;
    ib_xor(ib_ksum(t, c), (const unsigned char *)key, t->config.key_size);
    if (t->config.value_size > 0) {
      ib_xor(ib_vsum(t, c), (const unsigned char *)value,
             t->config.value_size);
    }
  }
  return DS_OK;
}

ds_status_t ds_iblt_insert(ds_iblt_t *iblt, const void *key,
                           const void *value) {
  return ib_apply(iblt, key, value, 1);
}

ds_status_t ds_iblt_erase(ds_iblt_t *iblt, const void *key,
                          const void *value) {
  return ib_apply(iblt, key, value, -1);
}

static bool ib_pure(const ds_iblt_t *t, size_t c) {
  size_t per = t->cells / t->config.hashes;
  return (t->counts[c] == 1 || t->counts[c] == -1) &&
         t->hash_sums[c] == ib_check(t, ib_ksum(t, c)) &&
         ib_cell(t, ib_ksum(t, c), (unsigned int)(c / per)) == c;
}

static bool ib_cell_empty(const ds_iblt_t *t, size_t c) {
  size_t i;
  if (t->counts[c] != 0 || t->hash_sums[c] != 0) {
    return false;
  }
  for (i = 0; i < t->config.key_size; i++) {
    if (ib_ksum(t, c)[i] != 0) {
      return false;
    }
  }
  for (i = 0; i < t->config.value_size; i++) {
    if (ib_vsum(t, c)[i] != 0) {
      return false;
    }
  }
  return true;
}

ds_status_t ds_iblt_get(const ds_iblt_t *iblt, const void *key,
                        void *out_value) {
  unsigned int j;
  size_t c;
  if (iblt == NULL || key == NULL) {
    return DS_ERR_NULL;
  }
  if (iblt->cells == 0) {
    return DS_ERR_STATE;
  }
  for (j = 0; j < iblt->config.hashes; j++) {
    c = ib_cell(iblt, key, j);
    if (ib_cell_empty(iblt, c)) {
      return DS_NOT_FOUND;
    }
    if (iblt->counts[c] == 1 && iblt->hash_sums[c] == ib_check(iblt, key) &&
        memcmp(ib_ksum(iblt, c), key, iblt->config.key_size) == 0) {
      if (out_value != NULL && iblt->config.value_size > 0) {
        memcpy(out_value, ib_vsum(iblt, c), iblt->config.value_size);
      }
      return DS_OK;
    }
    if (ib_pure(iblt, c)) {
      return DS_NOT_FOUND; /* the cell holds exactly one other key */
    }
  }
  return DS_ERR_STATE;
}

ds_status_t ds_iblt_subtract(ds_iblt_t *iblt, const ds_iblt_t *other) {
  size_t i;
  long difference;
  if (iblt == NULL || other == NULL) {
    return DS_ERR_NULL;
  }
  if (iblt->cells == 0 || other->cells == 0) {
    return DS_ERR_STATE;
  }
  if (iblt->cells != other->cells ||
      iblt->config.hash != other->config.hash ||
      (iblt->config.hash != ib_murmur &&
       iblt->config.user != other->config.user) ||
      iblt->config.hashes != other->config.hashes ||
      iblt->config.key_size != other->config.key_size ||
      iblt->config.value_size != other->config.value_size ||
      iblt->config.seed != other->config.seed) {
    return DS_ERR_INVALID;
  }
  for (i = 0; i < iblt->cells; i++) {
    if (!ds_long_sub(iblt->counts[i], other->counts[i], &difference)) {
      return DS_ERR_OVERFLOW;
    }
  }
  for (i = 0; i < iblt->cells; i++) {
    iblt->counts[i] -= other->counts[i];
    iblt->hash_sums[i] ^= other->hash_sums[i];
  }
  ib_xor(iblt->key_sums, other->key_sums, iblt->cells * iblt->config.key_size);
  if (iblt->config.value_size > 0) {
    ib_xor(iblt->value_sums, other->value_sums,
           iblt->cells * iblt->config.value_size);
  }
  return DS_OK;
}

bool ds_iblt_is_empty(const ds_iblt_t *iblt) {
  size_t i;
  if (iblt == NULL || iblt->cells == 0) {
    return false;
  }
  for (i = 0; i < iblt->cells; i++) {
    if (!ib_cell_empty(iblt, i)) {
      return false;
    }
  }
  return true;
}

ds_status_t ds_iblt_peel(ds_iblt_t *iblt, ds_iblt_visit_func_t visit,
                         void *user) {
  size_t i;
  bool progress = true;
  int sign;
  ds_status_t status;
  unsigned char *key;
  unsigned char *value;
  size_t peeled = 0;
  if (iblt == NULL) {
    return DS_ERR_NULL;
  }
  if (iblt->cells == 0) {
    return DS_ERR_STATE;
  }
  key = ib_ksum(iblt, iblt->cells);
  value = iblt->config.value_size == 0 ? NULL : ib_vsum(iblt, iblt->cells);
  while (progress) {
    progress = false;
    for (i = 0; i < iblt->cells; i++) {
      if (!ib_pure(iblt, i)) {
        continue;
      }
      sign = iblt->counts[i] > 0 ? 1 : -1;
      memcpy(key, ib_ksum(iblt, i), iblt->config.key_size);
      if (iblt->config.value_size > 0) {
        memcpy(value, ib_vsum(iblt, i), iblt->config.value_size);
      }
      /* A genuine peel retires at least one cell. A bad check hash can
       * manufacture false singletons. Bound work even in that case. */
      if (peeled == iblt->cells) {
        return DS_ERR_STATE;
      }
      status = ib_apply(iblt, key, value, -sign);
      if (status != DS_OK) {
        return status;
      }
      peeled++;
      progress = true;
      if (visit != NULL) {
        status = visit(key, value, sign, user);
        if (status != DS_OK) {
          return status;
        }
      }
    }
  }
  return ds_iblt_is_empty(iblt) ? DS_OK : DS_ERR_STATE;
}

ds_status_t ds_iblt_list(const ds_iblt_t *iblt, ds_iblt_visit_func_t visit,
                         void *user) {
  ds_iblt_t copy;
  ds_status_t status;
  if (iblt == NULL) {
    return DS_ERR_NULL;
  }
  if (iblt->cells == 0) {
    return DS_ERR_STATE;
  }
  status = ds_iblt_init(&copy, &iblt->config);
  if (status != DS_OK) {
    return status;
  }
  memcpy(copy.counts, iblt->counts, iblt->cells * sizeof(long));
  memcpy(copy.hash_sums, iblt->hash_sums, iblt->cells * sizeof(unsigned long));
  memcpy(copy.key_sums, iblt->key_sums, iblt->cells * iblt->config.key_size);
  if (iblt->config.value_size > 0) {
    memcpy(copy.value_sums, iblt->value_sums,
           iblt->cells * iblt->config.value_size);
  }
  status = ds_iblt_peel(&copy, visit, user);
  ds_iblt_destroy(&copy);
  return status;
}
