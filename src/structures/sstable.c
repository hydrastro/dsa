#include "core/callback.h"
#include "core/image.h"
#include "core/requests.h"
#include "core/reset.h"
#include "structures/sstable_internal.h"
#include <dsa/algorithms/kway_merge.h>
#include <dsa/core/checked.h>
#include <dsa/core/platform.h>
#include <dsa/core/stage.h>
#include <dsa/structures/sstable.h>
#include <limits.h>
#include <string.h>

#define SST_MAGIC_V1 0x53535442UL /* version 1 */
#define SST_MAGIC_V2 0x32545353UL /* bytes "SST2" */
#define SST_MAGIC_V3 0x33545353UL /* bytes "SST3" */
#define SST_FOOTER_V1 28
#define SST_FOOTER_V2 32
#define SST_FOOTER_V3 36
#define SST_MAXLEN DS_SSTABLE_MAX_LEN

/* ---- encoding helpers
 * -------------------------------------------------------
 */

/* version 1 checksum */
static unsigned long sst_fnv(const unsigned char *p, size_t n) {
  unsigned long h = 2166136261UL;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= p[i];
    h = (h * 16777619UL) & 0xFFFFFFFFUL;
  }
  return h;
}

unsigned long ds_sstable_crc32c(unsigned long crc, const void *p, size_t n) {
  if ((p == NULL && n != 0) || !DS_OCTETS_FIT(p, n)) {
    return 0;
  }
  return image_crc32c(crc, p, n);
}

static unsigned long sst_key_hash(const unsigned char *p, size_t n) {
  unsigned long h = sst_fnv(p, n);
  h ^= h >> 16;
  h = (h * 0x85EBCA6BUL) & 0xFFFFFFFFUL;
  h ^= h >> 13;
  h = (h * 0xC2B2AE35UL) & 0xFFFFFFFFUL;
  h ^= h >> 16;
  return h;
}

/* the hash AMQ filters take: as wide as unsigned long */
static unsigned long sst_amq_hash(const unsigned char *p, size_t n) {
#if DS_ULONG_IS_64
  unsigned long h = 0xCBF29CE484222325UL;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= p[i];
    h *= 0x100000001B3UL;
  }
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDUL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53UL;
  h ^= h >> 33;
  return h;
#else
  return sst_key_hash(p, n);
#endif
}

/* a key hash folded and mixed to 32 bits (the Bloom filter's) */
static unsigned long sst_mix32(unsigned long h) {
#if DS_ULONG_IS_64
  h ^= h >> 32;
#endif
  h &= 0xFFFFFFFFUL;
  h ^= h >> 16;
  h = (h * 0x85EBCA6BUL) & 0xFFFFFFFFUL;
  h ^= h >> 13;
  h = (h * 0xC2B2AE35UL) & 0xFFFFFFFFUL;
  h ^= h >> 16;
  return h;
}

/* a key hash mixed to the width of unsigned long (AMQ filters') */
static unsigned long sst_mix_wide(unsigned long h) {
#if DS_ULONG_IS_64
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDUL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53UL;
  h ^= h >> 33;
  return h;
#else
  return sst_mix32(h);
#endif
}

/* the hash a filter takes for a key: the comparator's key hash, mixed, for
 * a keyed filter, otherwise a hash of the bytes */
static unsigned long sst_hash_for(bool amq, const ds_sstable_key_hash_t *kh,
                                  const unsigned char *p, size_t n) {
  if (kh != NULL) {
    unsigned long h = kh->hash(p, n, kh->user);
    return amq ? sst_mix_wide(h) : sst_mix32(h);
  }
  return amq ? sst_amq_hash(p, n) : sst_key_hash(p, n);
}

static unsigned long sst_filter_hash(const ds_sstable_builder_t *b,
                                     const unsigned char *p, size_t n) {
  return sst_hash_for(b->filter_ops != NULL, b->keyed ? &b->key_hash : NULL, p,
                      n);
}

static int sst_bytewise_cmp(const unsigned char *a, size_t na,
                            const unsigned char *b, size_t nb, void *user) {
  size_t n = na < nb ? na : nb;
  int c = n == 0 ? 0 : memcmp(a, b, n);
  (void)user;
  if (c != 0) {
    return c;
  }
  return (na > nb) - (na < nb);
}

static const ds_sstable_comparator_t sst_bytewise = {sst_bytewise_cmp, NULL,
                                                     0UL};

const ds_sstable_comparator_t *ds_sstable_bytewise(void) {
  return &sst_bytewise;
}

static int sst_cmp(const ds_sstable_comparator_t *c, const unsigned char *a,
                   size_t na, const unsigned char *b, size_t nb) {
  return c->compare(a, na, b, nb, c->user);
}

/* NULL means bytewise; a comparator needs compare, and id 0 is reserved */
static bool sst_cmp_valid(const ds_sstable_comparator_t *c) {
  return c == NULL || (c->compare != NULL && !DS_ABOVE_U32(c->id) &&
                       (c->id != 0 || c->compare == sst_bytewise_cmp));
}

static ds_status_t sst_grow(ds_context_t *ctx, unsigned char **buf,
                            size_t *cap, size_t need) {
  ds_status_t alloc_status;
  size_t nc;
  void *q;
  if (need <= *cap) {
    return DS_OK;
  }
  nc = *cap < 256 ? 256 : *cap;
  while (nc < need) {
    if (nc > ((size_t)-1) / 2) {
      nc = need;
      break;
    }
    nc *= 2;
  }
  q = ds_request_resize(&alloc_status, ctx, *buf, *cap, nc, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  *buf = (unsigned char *)q;
  *cap = nc;
  return DS_OK;
}

static ds_status_t sst_put(ds_context_t *ctx, unsigned char **buf, size_t *len,
                           size_t *cap, const void *p, size_t n) {
  size_t need;
  ds_status_t st;
  if (!ds_size_add(*len, n, &need)) {
    return DS_ERR_OVERFLOW;
  }
  st = sst_grow(ctx, buf, cap, need);
  if (st != DS_OK) {
    return st;
  }
  if (n > 0) {
    memcpy(*buf + *len, p, n);
  }
  *len += n;
  return DS_OK;
}

static ds_status_t sst_put_varint(ds_context_t *ctx, unsigned char **buf,
                                  size_t *len, size_t *cap, unsigned long v) {
  unsigned char tmp[10];
  size_t n = 0;
  do {
    unsigned char c = (unsigned char)(v & 0x7FUL);
    v >>= 7;
    tmp[n++] = (unsigned char)(c | (v != 0 ? 0x80 : 0));
  } while (v != 0 && n < sizeof(tmp));
  return sst_put(ctx, buf, len, cap, tmp, n);
}

/* decode a varint of at most 32 bits at *pos below end; false when it is
 * truncated or longer than 32 bits */
static bool sst_get_varint(const unsigned char *p, size_t end, size_t *pos,
                           unsigned long *out) {
  unsigned long v = 0;
  unsigned shift = 0;
  while (*pos < end && shift <= 28) {
    unsigned char c = p[(*pos)++];
    if (shift == 28 && (c & 0xF0) != 0) {
      return false;
    }
    v |= (unsigned long)(c & 0x7F) << shift;
    if ((c & 0x80) == 0) {
      *out = v;
      return true;
    }
    shift += 7;
  }
  return false;
}

/* [off, off + size) inside [0, limit) */
static bool sst_range(size_t off, size_t size, size_t limit) {
  return off <= limit && size <= limit - off;
}

/* base + rel when it is below limit */
static bool sst_at(size_t base, unsigned long rel, size_t limit, size_t *out) {
  if (base >= limit || rel >= (unsigned long)(limit - base)) {
    return false;
  }
  *out = base + (size_t)rel;
  return true;
}

/* ---- builder
 * ----------------------------------------------------------------
 */

void ds_sstable_options_init(ds_sstable_options_t *options) {
  if (options != NULL) {
    DS_RESET_OBJECT(ds_sstable_options_t, *options);
  }
}

/* an AMQ backend a table can carry: it saves images and loads them */
static bool sst_amq_usable(const ds_amq_ops_t *ops) {
  return ops->save != NULL && ops->load != NULL && ops->id >= 1 &&
         ops->id <= 255;
}

ds_status_t ds_sstable_builder_init_opts(ds_sstable_builder_t *b,
                                         const ds_sstable_options_t *options,
                                         ds_context_t *context) {
  ds_sstable_options_t def;
  if (b == NULL) {
    return DS_ERR_NULL;
  }
  if (options == NULL) {
    ds_sstable_options_init(&def);
    options = &def;
  }
  if (options->bits_per_key > 32 || !sst_cmp_valid(options->comparator) ||
      (options->filter != NULL && options->bits_per_key != 0)) {
    return DS_ERR_INVALID;
  }
  if (options->filter != NULL) {
    if (!sst_amq_usable(options->filter)) {
      return DS_ERR_UNSUPPORTED;
    }
    if (ds_amq_check_ops(options->filter) != DS_OK) {
      return DS_ERR_INVALID;
    }
  }
  DS_RESET_OBJECT(ds_sstable_builder_t, *b);
  b->block_size = options->block_size == 0 ? 4096 : options->block_size;
  b->restart_interval =
      options->restart_interval == 0 ? 16 : options->restart_interval;
  b->bits_per_key = options->bits_per_key;
  b->filter_ops = options->filter;
  b->filter_fp_bits = options->filter_fp_bits;
  b->cmp = options->comparator == NULL ? sst_bytewise : *options->comparator;
  /* Filters hash bytes, which a custom order may not respect (it can
   * equate different spellings of a key): such tables keep a filter only
   * with a key hash consistent with the order. */
  if (b->cmp.id != 0) {
    if (options->key_hash != NULL && options->key_hash->hash != NULL) {
      b->keyed = true;
      b->key_hash = *options->key_hash;
    } else {
      b->bits_per_key = 0;
      b->filter_ops = NULL;
    }
  }
  b->context = context != NULL ? context : ds_default_context();
  return DS_OK;
}

ds_status_t ds_sstable_builder_init_cmp(ds_sstable_builder_t *b,
                                        size_t block_size,
                                        size_t restart_interval,
                                        size_t bits_per_key,
                                        const ds_sstable_comparator_t *cmp,
                                        ds_context_t *context) {
  ds_sstable_options_t o;
  ds_sstable_options_init(&o);
  o.block_size = block_size;
  o.restart_interval = restart_interval;
  o.bits_per_key = bits_per_key;
  o.comparator = cmp;
  return ds_sstable_builder_init_opts(b, &o, context);
}

ds_status_t ds_sstable_builder_init(ds_sstable_builder_t *b, size_t block_size,
                                    size_t restart_interval,
                                    size_t bits_per_key,
                                    ds_context_t *context) {
  return ds_sstable_builder_init_cmp(b, block_size, restart_interval,
                                     bits_per_key, NULL, context);
}

void ds_sstable_builder_destroy(ds_sstable_builder_t *b) {
  if (b == NULL) {
    return;
  }
  ds_context_free(b->context, b->buf);
  ds_context_free(b->context, b->restarts);
  ds_context_free(b->context, b->last_key);
  ds_context_free(b->context, b->index);
  ds_context_free(b->context, b->hashes);
  DS_RESET_OBJECT(ds_sstable_builder_t, *b);
}

/* Streaming and contiguous builders share the encoder. On the streaming
 * path buf contains just the current block. written is the file position
 * at its start, and crc covers exactly that prefix. */
struct ds_sstable_writer {
  ds_sstable_builder_t builder;
  ds_sstable_sink_t sink;
  size_t written;
  unsigned long crc;
  bool busy;
};

void ds_sstable_sink_init(ds_sstable_sink_t *sink) {
  if (sink != NULL) {
    DS_RESET_OBJECT(ds_sstable_sink_t, *sink);
  }
}

static bool sst_fits(size_t base, size_t count) {
  return base <= SST_MAXLEN && count <= SST_MAXLEN - base &&
         count <= (size_t)-1 - base;
}

static bool sst_meta_fits(const ds_sstable_writer_t *w, size_t length) {
  return w == NULL || w->sink.max_metadata_bytes == 0 ||
         length <= w->sink.max_metadata_bytes;
}

static ds_status_t sst_flush_block(ds_sstable_builder_t *b,
                                   ds_sstable_writer_t *w) {
  unsigned char u[4], vbuf[20];
  unsigned char *vb = vbuf;
  size_t vl = 0, vc = sizeof(vbuf);
  size_t i, size, restarts, metadata, extra;
  size_t start = w == NULL ? b->block_start : w->written;
  ds_status_t st;
  if (b->block_entries == 0) {
    return DS_OK;
  }
  if (!ds_size_mul_add(b->restart_count, 4, 4, &restarts) ||
      !ds_size_add(b->len - b->block_start, restarts, &size) ||
      !sst_fits(start, size) ||
      (w != NULL && w->sink.max_block_bytes != 0 &&
       size > w->sink.max_block_bytes)) {
    return DS_ERR_OVERFLOW;
  }
  /* Index values contain absolute offsets even when buf is reused. */
  st = sst_put_varint(NULL, &vb, &vl, &vc, (unsigned long)start);
  if (st == DS_OK) {
    st = sst_put_varint(NULL, &vb, &vl, &vc, (unsigned long)size);
  }
  if (st != DS_OK) {
    return st;
  }
  extra = sst_entry_bytes(0, b->last_len, vl);
  if (!ds_size_add(b->index_len, extra, &metadata) ||
      !ds_size_mul_add(b->index_entries, 4, 8, &restarts) ||
      !ds_size_add(metadata, restarts, &metadata) ||
      !sst_fits(start + size, metadata) || !sst_meta_fits(w, metadata)) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < b->restart_count && st == DS_OK; i++) {
    image_put32(u, b->restarts[i]);
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, u, 4);
  }
  if (st == DS_OK) {
    image_put32(u, (unsigned long)b->restart_count);
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, u, 4);
  }
  if (st == DS_OK) {
    st = sst_put_varint(b->context, &b->index, &b->index_len, &b->index_cap, 0);
  }
  if (st == DS_OK) {
    st = sst_put_varint(b->context, &b->index, &b->index_len, &b->index_cap,
                        (unsigned long)b->last_len);
  }
  if (st == DS_OK) {
    st = sst_put_varint(b->context, &b->index, &b->index_len, &b->index_cap,
                        (unsigned long)vl << 1);
  }
  if (st == DS_OK) {
    st = sst_put(b->context, &b->index, &b->index_len, &b->index_cap,
                 b->last_key, b->last_len);
  }
  if (st == DS_OK) {
    st = sst_put(b->context, &b->index, &b->index_len, &b->index_cap, vbuf, vl);
  }
  if (st == DS_OK && w != NULL) {
    st = ds_callback_status(w->sink.write(w->sink.user, b->buf, size));
    if (st == DS_OK) {
      w->crc = image_crc32c(w->crc, b->buf, size);
      w->written += size;
      b->len = 0;
    }
  }
  if (st == DS_OK) {
    b->index_entries++;
    b->block_start = b->len;
    b->block_entries = 0;
    b->restart_count = 0;
  }
  return st;
}

static ds_status_t sst_reserve_longs(ds_context_t *ctx, unsigned long **arr,
                                     size_t *cap, size_t first) {
  ds_status_t alloc_status;
  size_t nc = *cap < first / 2 ? first : *cap * 2;
  size_t bytes;
  void *q;
  if (*cap > ((size_t)-1) / 2 ||
      !ds_size_mul(nc, sizeof(unsigned long), &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  q = ds_request_resize(
      &alloc_status, ctx, *arr, *cap * sizeof(unsigned long), bytes, 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  *arr = (unsigned long *)q;
  *cap = nc;
  return DS_OK;
}

static ds_status_t sst_add(ds_sstable_builder_t *b, ds_sstable_writer_t *w,
                           const void *key, size_t key_len, const void *value,
                           size_t value_len, bool tombstone) {
  const unsigned char *k = (const unsigned char *)key;
  size_t shared = 0;
  size_t limit = w == NULL ? 0 : w->sink.max_block_bytes;
  size_t base = w == NULL ? 0 : w->written;
  bool restart;
  ds_status_t st;
  if (b == NULL || (key == NULL && key_len > 0) ||
      (value == NULL && value_len > 0)) {
    return DS_ERR_NULL;
  }
  if (b->error != DS_OK) {
    return b->error;
  }
  if (!sst_record_fits(key_len, value_len, limit) ||
      !sst_fits(base, b->len) ||
      !sst_fits(base + b->len, key_len + value_len + 64)) {
    return DS_ERR_OVERFLOW;
  }
  if (!DS_OCTETS_FIT(key, key_len) || !DS_OCTETS_FIT(value, value_len)) {
    return DS_ERR_RANGE;
  }
  if (b->has_last &&
      sst_cmp(&b->cmp, b->last_key, b->last_len, k, key_len) >= 0) {
    return DS_ERR_INVALID;
  }
  restart = b->block_entries % b->restart_interval == 0;
  if (!restart) {
    size_t lim = b->last_len < key_len ? b->last_len : key_len;
    while (shared < lim && b->last_key[shared] == k[shared]) {
      shared++;
    }
  }
  if (limit != 0 && b->block_entries != 0) {
    size_t bytes = sst_entry_bytes(shared, key_len, value_len);
    size_t tail;
    if (!ds_size_mul_add(b->restart_count, 4, restart ? 8U : 4U, &tail) ||
        b->len > limit || bytes > limit - b->len ||
        tail > limit - b->len - bytes) {
      st = sst_flush_block(b, w);
      if (st != DS_OK) {
        b->error = st;
        return st;
      }
      restart = true;
      shared = 0;
    }
  }
  /* Reserve filter space before publishing a restart offset. */
  if (b->hash_count == b->hash_cap &&
      (b->bits_per_key > 0 || b->filter_ops != NULL)) {
    st = sst_reserve_longs(b->context, &b->hashes, &b->hash_cap, 64);
    if (st != DS_OK) {
      return st;
    }
  }
  if (restart) {
    if (b->restart_count == b->restart_cap) {
      st = sst_reserve_longs(b->context, &b->restarts, &b->restart_cap, 16);
      if (st != DS_OK) {
        return st;
      }
    }
    b->restarts[b->restart_count++] = (unsigned long)(b->len - b->block_start);
  }
  st = sst_put_varint(b->context, &b->buf, &b->len, &b->cap,
                      (unsigned long)shared);
  if (st == DS_OK) {
    st = sst_put_varint(b->context, &b->buf, &b->len, &b->cap,
                        (unsigned long)(key_len - shared));
  }
  if (st == DS_OK) {
    st = sst_put_varint(b->context, &b->buf, &b->len, &b->cap,
                        ((unsigned long)value_len << 1) |
                            (tombstone ? 1UL : 0UL));
  }
  if (st == DS_OK && key_len != shared) {
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, k + shared,
                 key_len - shared);
  }
  if (st == DS_OK) {
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, value, value_len);
  }
  if (st == DS_OK) {
    size_t lc = b->last_cap;
    st = sst_grow(b->context, &b->last_key, &lc, key_len + 1);
    b->last_cap = lc;
  }
  if (st != DS_OK) {
    b->error = st;
    return st;
  }
  if (key_len > 0) {
    memcpy(b->last_key, k, key_len);
  }
  b->last_len = key_len;
  b->has_last = true;
  if (b->bits_per_key > 0 || b->filter_ops != NULL) {
    b->hashes[b->hash_count++] = sst_filter_hash(b, k, key_len);
  }
  b->entries++;
  b->block_entries++;
  if (b->len - b->block_start >= b->block_size) {
    st = sst_flush_block(b, w);
    if (st != DS_OK) {
      b->error = st;
    }
  }
  return st;
}

ds_status_t ds_sstable_builder_add(ds_sstable_builder_t *b, const void *key,
                                   size_t key_len, const void *value,
                                   size_t value_len) {
  return sst_add(b, NULL, key, key_len, value, value_len, false);
}

ds_status_t ds_sstable_builder_add_tombstone(ds_sstable_builder_t *b,
                                             const void *key, size_t key_len) {
  return sst_add(b, NULL, key, key_len, NULL, 0, true);
}

static bool sst_bloom_params(size_t bits_per_key, size_t n, size_t *out_k,
                             size_t *out_bits) {
  size_t k = (bits_per_key * 69 + 50) / 100;
  size_t bits;
  if (!ds_size_mul(n, bits_per_key, &bits) || bits > SST_MAXLEN) {
    return false;
  }
  if (k < 1) {
    k = 1;
  }
  if (k > 30) {
    k = 30;
  }
  if (bits < 64) {
    bits = 64;
  }
  *out_k = k;
  if (bits > (size_t)-1 - 7) {
    return false;
  }
  *out_bits = (bits + 7) / 8 * 8;
  return true;
}

/* the AMQ filter over the collected hashes, appended as an image; a
 * backend with exact capacity that overflows is rebuilt larger */
static ds_status_t sst_put_amq(ds_sstable_builder_t *b,
                               const ds_sstable_writer_t *w) {
  ds_amq_t f;
  size_t capacity = b->hash_count;
  size_t len = 0;
  int attempt;
  ds_status_t st = DS_ERR_OVERFLOW;
  for (attempt = 0; attempt < 4 && st == DS_ERR_OVERFLOW; attempt++) {
    st = ds_amq_init(&f, b->filter_ops, capacity, b->filter_fp_bits,
                     b->context);
    if (st != DS_OK) {
      return st;
    }
    st = ds_amq_build(&f, b->hashes, b->hash_count);
    if (st == DS_ERR_OVERFLOW) {
      ds_amq_destroy(&f);
      if (!ds_size_mul(capacity < 16 ? 16 : capacity, 2, &capacity)) {
        return DS_ERR_OVERFLOW;
      }
    }
  }
  if (st == DS_ERR_OVERFLOW) {
    return st; /* every attempt overflowed; f is destroyed */
  }
  if (st == DS_OK) {
    st = ds_amq_save(&f, NULL, 0, &len);
  }
  if (st == DS_OK) {
    if (!sst_fits(b->len, len) || !sst_meta_fits(w, b->len + len)) {
      st = DS_ERR_OVERFLOW;
    } else {
      st = sst_grow(b->context, &b->buf, &b->cap, b->len + len);
    }
  }
  if (st == DS_OK) {
    st = ds_amq_save(&f, b->buf + b->len, len, &len);
  }
  if (st == DS_OK) {
    b->len += len;
  }
  ds_amq_destroy(&f);
  return st;
}

static ds_status_t sst_finish(ds_sstable_builder_t *b, ds_sstable_writer_t *w,
                              unsigned char **out, size_t *out_len) {
  unsigned char foot[SST_FOOTER_V3];
  size_t foot_len = SST_FOOTER_V2;
  unsigned char u[4];
  size_t base, index_off;
  size_t index_len;
  size_t filter_off;
  size_t filter_len = 0;
  size_t pos;
  size_t count = 0;
  ds_status_t st;
  if (b == NULL || (out == NULL && w == NULL) || out_len == NULL) {
    return DS_ERR_NULL;
  }
  if (b->error != DS_OK) {
    return b->error;
  }
  st = sst_flush_block(b, w);
  if (st != DS_OK || !sst_meta_fits(w, 4)) {
    b->error = st != DS_OK ? st : DS_ERR_OVERFLOW;
    return b->error;
  }
  base = w == NULL ? 0 : w->written;
  index_off = b->len;
  if (w != NULL) {
    /* Reuse the index allocation for the trailer. The data block has
     * already been delivered, and no restart can refer to its buffer. */
    ds_context_free(b->context, b->buf);
    b->buf = b->index;
    b->len = b->index_len;
    b->cap = b->index_cap;
    b->index = NULL;
    b->index_cap = 0;
  } else {
    st = sst_put(b->context, &b->buf, &b->len, &b->cap,
                 b->index, b->index_len);
  }
  /* Every index entry is a restart. Reacquire the entry base after
   * each append because a streaming trailer can move on growth. */
  for (pos = 0; pos < b->index_len && st == DS_OK; count++) {
    const unsigned char *entries = w == NULL ? b->index : b->buf;
    unsigned long sh, un, vf;
    image_put32(u, (unsigned long)pos);
    if (!sst_get_varint(entries, b->index_len, &pos, &sh) ||
        !sst_get_varint(entries, b->index_len, &pos, &un) ||
        !sst_get_varint(entries, b->index_len, &pos, &vf)) {
      st = DS_ERR_INTERNAL;
      break;
    }
    pos += un + (vf >> 1);
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, u, 4);
  }
  if (st == DS_OK) {
    image_put32(u, (unsigned long)count);
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, u, 4);
  }
  index_len = b->len - index_off;
  filter_off = b->len;
  if (st == DS_OK && b->filter_ops != NULL) {
    st = sst_put_amq(b, w);
    filter_len = b->len - filter_off;
    foot_len = SST_FOOTER_V3;
  } else if (st == DS_OK && b->bits_per_key > 0) {
    size_t k;
    size_t bits;
    size_t i;
    unsigned char kb;
    if (b->keyed) {
      foot_len = SST_FOOTER_V3; /* the kind field carries the flag */
    }
    if (!sst_bloom_params(b->bits_per_key, b->hash_count, &k, &bits)) {
      st = DS_ERR_OVERFLOW;
    }
    if (st == DS_OK) {
      kb = (unsigned char)k;
      st = sst_put(b->context, &b->buf, &b->len, &b->cap, &kb, 1);
    }
    if (st == DS_OK) {
      if (!sst_fits(b->len, bits / 8) ||
          !sst_meta_fits(w, b->len + bits / 8)) {
        st = DS_ERR_OVERFLOW;
      } else {
        st = sst_grow(b->context, &b->buf, &b->cap, b->len + bits / 8);
      }
    }
    if (st == DS_OK) {
      unsigned char *f = b->buf + b->len;
      memset(f, 0, bits / 8);
      for (i = 0; i < b->hash_count; i++) {
        unsigned long h = b->hashes[i];
        unsigned long delta = ((h >> 17) | (h << 15)) & 0xFFFFFFFFUL;
        size_t j;
        for (j = 0; j < k; j++) {
          size_t bit = (size_t)(h % (unsigned long)bits);
          f[bit / 8] = (unsigned char)(f[bit / 8] | (1U << (bit % 8)));
          h = (h + delta) & 0xFFFFFFFFUL;
        }
      }
      b->len += bits / 8;
    }
    filter_len = b->len - filter_off;
  }
  if (st == DS_OK && (!sst_fits(base, b->len) ||
                      !sst_fits(base + b->len, foot_len))) {
    st = DS_ERR_OVERFLOW;
  }
  if (st == DS_OK) {
    unsigned long crc;
    size_t fields = foot_len - 8;
    image_put32(foot, (unsigned long)(base + index_off));
    image_put32(foot + 4, (unsigned long)index_len);
    image_put32(foot + 8, (unsigned long)(base + filter_off));
    image_put32(foot + 12, (unsigned long)filter_len);
    image_put32(foot + 16, (unsigned long)b->entries);
    image_put32(foot + 20, b->cmp.id);
    if (foot_len == SST_FOOTER_V3) {
      image_put32(foot + 24,
                  (b->filter_ops != NULL ? DS_SSTABLE_FILTER_AMQ
                                         : DS_SSTABLE_FILTER_BLOOM) |
                      (b->keyed ? DS_SSTABLE_FILTER_KEYED : 0U));
    }
    /* the checksum covers the data and the footer fields before it */
    crc = image_crc32c(w == NULL ? 0 : w->crc, b->buf, b->len);
    crc = image_crc32c(crc, foot, fields);
    image_put32(foot + fields, crc);
    image_put32(foot + fields + 4,
                foot_len == SST_FOOTER_V3 ? SST_MAGIC_V3 : SST_MAGIC_V2);
    st = sst_put(b->context, &b->buf, &b->len, &b->cap, foot, foot_len);
  }
  if (st == DS_OK && w != NULL) {
    st = ds_callback_status(w->sink.write(w->sink.user, b->buf, b->len));
  }
  if (st != DS_OK) {
    b->error = st;
    return st;
  }
  *out_len = base + b->len;
  if (w == NULL) {
    *out = b->buf;
    b->buf = NULL;
    b->len = b->cap = 0;
  }
  b->error = DS_ERR_STATE; /* spent */
  return DS_OK;
}

ds_status_t ds_sstable_builder_finish(ds_sstable_builder_t *b,
                                      unsigned char **out, size_t *out_len) {
  return sst_finish(b, NULL, out, out_len);
}

ds_status_t ds_sstable_writer_create(const ds_sstable_options_t *options,
                                     const ds_sstable_sink_t *sink,
                                     ds_context_t *context,
                                     ds_sstable_writer_t **out) {
  ds_sstable_writer_t *w;
  ds_sstable_builder_t b;
  ds_status_t st;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (sink == NULL || sink->write == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_sstable_builder_init_opts(&b, options, context);
  if (st != DS_OK) {
    return st;
  }
  w = (ds_sstable_writer_t *)ds_request_array(&st, context, 1, sizeof(*w));
  if (st != DS_OK) {
    return st;
  }
  DS_RESET_OBJECT(ds_sstable_writer_t, *w);
  w->builder = b;
  w->sink = *sink;
  *out = w;
  return DS_OK;
}

static ds_status_t sst_write_record(ds_sstable_writer_t *w,
                                    const void *key, size_t key_len,
                                    const void *value, size_t value_len,
                                    bool tombstone) {
  ds_status_t st;
  if (w == NULL) {
    return DS_ERR_NULL;
  }
  if (w->busy) {
    return DS_ERR_STATE;
  }
  if (w->builder.error != DS_OK) {
    return w->builder.error;
  }
  w->busy = true;
  st = sst_add(&w->builder, w, key, key_len, value, value_len, tombstone);
  w->builder.error = st;
  w->busy = false;
  return st;
}

ds_status_t ds_sstable_writer_add(ds_sstable_writer_t *writer,
                                  const void *key, size_t key_len,
                                  const void *value, size_t value_len) {
  return sst_write_record(writer, key, key_len, value, value_len, false);
}

ds_status_t ds_sstable_writer_add_tombstone(ds_sstable_writer_t *writer,
                                            const void *key, size_t key_len) {
  return sst_write_record(writer, key, key_len, NULL, 0, true);
}

ds_status_t ds_sstable_writer_finish(ds_sstable_writer_t *w, size_t *out_len) {
  ds_status_t st;
  if (w == NULL || out_len == NULL) {
    return DS_ERR_NULL;
  }
  if (w->busy) {
    return DS_ERR_STATE;
  }
  w->busy = true;
  st = sst_finish(&w->builder, w, NULL, out_len);
  w->busy = false;
  return st;
}

ds_status_t ds_sstable_writer_destroy(ds_sstable_writer_t *w) {
  ds_context_t *ctx;
  if (w == NULL) {
    return DS_OK;
  }
  if (w->busy) {
    return DS_ERR_STATE;
  }
  w->busy = true;
  ctx = w->builder.context;
  ds_sstable_builder_destroy(&w->builder);
  return ds_context_free(ctx, w);
}

/* ---- reader
 * -----------------------------------------------------------------
 */

struct ds_sstable_reader {
  ds_sstable_source_t source;
  ds_context_t *context;
  unsigned char *metadata;
  size_t metadata_len;
  size_t data_end;
  ds_sstable_iter_t lookup;
};

static bool sst_is_open(const ds_sstable_t *t) {
  return t != NULL && (t->data != NULL || t->reader != NULL);
}

static void sst_index_view(const ds_sstable_t *t, ds_sstable_t *view) {
  *view = *t;
  if (t->reader != NULL) {
    view->data = t->reader->metadata;
    view->len = t->reader->metadata_len;
    view->index_off = 0;
  }
}

static const unsigned char *sst_filter_bytes(const ds_sstable_t *t) {
  if (t->filter_len == 0) {
    return NULL;
  }
  return t->reader == NULL
             ? t->data + t->filter_off
             : t->reader->metadata + (t->filter_off - t->reader->data_end);
}

static size_t sst_data_end(const ds_sstable_t *t) {
  return t->reader == NULL ? t->index_off : t->reader->data_end;
}

static ds_status_t sst_source_read(const ds_sstable_source_t *source,
                                   size_t offset, void *buf, size_t count) {
  ds_status_t st;
  if (!sst_range(offset, count, source->length)) {
    return DS_ERR_INVALID;
  }
  if (count == 0) {
    return DS_OK;
  }
  st = source->read(source->user, offset, buf, count);
  if (st == DS_OK && !DS_OCTETS_FIT(buf, count)) {
    return DS_ERR_INVALID;
  }
  return st > DS_OK ? DS_ERR_CALLBACK : st;
}

void ds_sstable_source_init(ds_sstable_source_t *source) {
  if (source != NULL) {
    DS_RESET_OBJECT(ds_sstable_source_t, *source);
  }
}

/* restart array of a block [off, off + size) that must lie below limit */
static bool sst_block_restarts(const ds_sstable_t *t, size_t off, size_t size,
                               size_t limit, size_t *out_count,
                               size_t *out_entries_end) {
  unsigned long n;
  if (size < 4 || !sst_range(off, size, limit)) {
    return false;
  }
  n = image_get32(t->data + off + size - 4);
  if (n > (unsigned long)((size - 4) / 4)) {
    return false;
  }
  *out_count = (size_t)n;
  *out_entries_end = off + size - 4 - 4 * (size_t)n;
  return true;
}

/* Parse a suffix containing the complete footer. No data access here. */
static bool sst_field(const unsigned char *p, size_t *dest) {
  unsigned long value = image_get32(p);
  *dest = (size_t)value;
  return (unsigned long)*dest == value;
}

static ds_status_t sst_footer(ds_sstable_t *t, const unsigned char *tail,
                              size_t tail_len, size_t len,
                              const ds_sstable_comparator_t *cmp,
                              size_t *out_foot) {
  unsigned long magic, id, kind = 0;
  bool have_kind = false;
  const unsigned char *f;
  size_t foot, body;
  if (!sst_cmp_valid(cmp) || len < SST_FOOTER_V1 || len > SST_MAXLEN ||
      tail_len < SST_FOOTER_V1) {
    return DS_ERR_INVALID;
  }
  if (cmp == NULL) {
    cmp = &sst_bytewise;
  }
  magic = image_get32(tail + tail_len - 4);
  if (magic == SST_MAGIC_V3) {
    foot = SST_FOOTER_V3;
  } else if (magic == SST_MAGIC_V2) {
    foot = SST_FOOTER_V2;
  } else if (magic == SST_MAGIC_V1) {
    foot = SST_FOOTER_V1;
  } else {
    return DS_ERR_INVALID;
  }
  if (tail_len < foot || len < foot) {
    return DS_ERR_INVALID;
  }
  f = tail + tail_len - foot;
  t->version = magic == SST_MAGIC_V3 ? 3U : magic == SST_MAGIC_V2 ? 2U : 1U;
  id = t->version == 1 ? 0 : image_get32(f + 20);
  if (id != cmp->id) {
    return DS_ERR_INVALID;
  }
  if (t->version == 3) {
    kind = image_get32(f + 24);
    have_kind = true;
  }
  body = len - foot;
  t->len = len;
  if (!sst_field(f, &t->index_off) || !sst_field(f + 4, &t->index_len) ||
      !sst_field(f + 8, &t->filter_off) ||
      !sst_field(f + 12, &t->filter_len) || !sst_field(f + 16, &t->entries)) {
    return DS_ERR_INVALID;
  }
  t->cmp = *cmp;
  if (!sst_range(t->index_off, t->index_len, body) || t->index_len < 4 ||
      (t->filter_len != 0 &&
       (t->filter_off < t->index_off + t->index_len ||
        !sst_range(t->filter_off, t->filter_len, body)))) {
    return DS_ERR_INVALID;
  }
  if (!have_kind) {
    kind =
        t->filter_len >= 2 ? DS_SSTABLE_FILTER_BLOOM : DS_SSTABLE_FILTER_NONE;
  }
  t->keyed = (kind & DS_SSTABLE_FILTER_KEYED) != 0;
  kind &= ~(unsigned long)DS_SSTABLE_FILTER_KEYED;
  if (kind > DS_SSTABLE_FILTER_AMQ ||
      (t->keyed && (cmp->id == 0 || kind == DS_SSTABLE_FILTER_NONE))) {
    return DS_ERR_INVALID;
  }
  t->filter_kind = (unsigned)kind;
  *out_foot = foot;
  return DS_OK;
}

static ds_status_t sst_metadata(ds_sstable_t *t) {
  ds_sstable_t v;
  const unsigned char *f = sst_filter_bytes(t);
  size_t n, end;
  sst_index_view(t, &v);
  if (!sst_block_restarts(&v, v.index_off, v.index_len, v.len, &n, &end)) {
    return DS_ERR_INVALID;
  }
  if (t->filter_kind == DS_SSTABLE_FILTER_NONE) {
    return t->version < 3 || t->filter_len == 0 ? DS_OK : DS_ERR_INVALID;
  }
  if (t->filter_kind == DS_SSTABLE_FILTER_BLOOM) {
    return t->filter_len >= 2 && t->filter_len - 1 <= (size_t)-1 / 8 &&
                   (unsigned long)(t->filter_len - 1) <= ULONG_MAX / 8 &&
                   f[0] >= 1 && f[0] <= 30
               ? DS_OK
               : DS_ERR_INVALID;
  }
  if (t->filter_kind == DS_SSTABLE_FILTER_AMQ) {
    ds_amq_image_t info;
    ds_status_t st;
    DS_RESET_OBJECT(ds_amq_image_t, info);
    st = ds_amq_image_info(f, t->filter_len, &info);
    t->filter_id = info.id;
    return (st == DS_OK && info.length == t->filter_len) ||
                   st == DS_ERR_UNSUPPORTED
               ? DS_OK
               : DS_ERR_INVALID;
  }
  return DS_ERR_INVALID;
}

static ds_status_t sst_load_filter(ds_sstable_t *t, const ds_amq_ops_t *filter,
                                   ds_context_t *context) {
  const unsigned char *img;
  ds_status_t st;
  if (t->filter_kind != DS_SSTABLE_FILTER_AMQ ||
      (t->cmp.id != 0 && !t->keyed)) {
    return DS_OK;
  }
  img = sst_filter_bytes(t);
  if (filter != NULL && filter->id == t->filter_id) {
    st = ds_amq_load_with(&t->amq, filter, img, t->filter_len, context);
  } else {
    st = ds_amq_load(&t->amq, img, t->filter_len, context);
  }
  return st == DS_ERR_UNSUPPORTED ? DS_OK : st;
}

ds_status_t ds_sstable_open_cmp(ds_sstable_t *t, const void *data, size_t len,
                                const ds_sstable_comparator_t *cmp) {
  const unsigned char *p = (const unsigned char *)data;
  size_t foot;
  ds_status_t st;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_sstable_t, *t);
  if (data == NULL) {
    return DS_ERR_NULL;
  }
  if (len > SST_MAXLEN || !DS_OCTETS_FIT(p, len)) {
    return DS_ERR_INVALID;
  }
  st = sst_footer(t, p, len, len, cmp, &foot);
  if (st == DS_OK) {
    unsigned long actual =
        t->version == 1
            ? sst_fnv(p, len - foot)
            : image_crc32c(0, p, len - 8);
    if (image_get32(p + len - 8) != actual) {
      st = DS_ERR_INVALID;
    }
  }
  if (st == DS_OK) {
    t->data = p;
    st = sst_metadata(t);
  }
  if (st != DS_OK) {
    DS_RESET_OBJECT(ds_sstable_t, *t);
  }
  return st;
}

ds_status_t ds_sstable_open_ex(ds_sstable_t *t, const void *data, size_t len,
                               const ds_sstable_comparator_t *cmp,
                               const ds_amq_ops_t *filter,
                               ds_context_t *context) {
  ds_status_t st = ds_sstable_open_cmp(t, data, len, cmp);
  if (st == DS_OK) {
    st = sst_load_filter(t, filter, context);
  }
  if (st != DS_OK && t != NULL) {
    ds_sstable_close(t);
  }
  return st;
}

ds_status_t ds_sstable_open_reader(ds_sstable_t *t,
                                   const ds_sstable_source_t *source,
                                   const ds_sstable_comparator_t *cmp,
                                   const ds_amq_ops_t *filter,
                                   ds_context_t *context) {
  unsigned char tail[SST_FOOTER_V3], scratch[4096];
  size_t tail_len, foot, pos, span, meta_len;
  unsigned long checksum, expected;
  struct ds_sstable_reader *r;
  ds_status_t st;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_sstable_t, *t);
  if (source == NULL || source->read == NULL) {
    return DS_ERR_NULL;
  }
  if (source->length < SST_FOOTER_V1 || source->length > SST_MAXLEN) {
    return DS_ERR_INVALID;
  }
  tail_len = source->length < sizeof(tail) ? source->length : sizeof(tail);
  st = sst_source_read(source, source->length - tail_len, tail, tail_len);
  if (st != DS_OK) {
    return st;
  }
  st = sst_footer(t, tail, tail_len, source->length, cmp, &foot);
  if (st != DS_OK) {
    goto fail;
  }
  span = t->version == 1 ? t->len - foot : t->len - 8;
  checksum = t->version == 1 ? 2166136261UL : 0;
  expected = image_get32(tail + tail_len - 8);
  for (pos = 0; pos < span;) {
    size_t n = span - pos, i;
    if (n > sizeof(scratch)) {
      n = sizeof(scratch);
    }
    st = sst_source_read(source, pos, scratch, n);
    if (st != DS_OK) {
      goto fail;
    }
    if (t->version == 1) {
      for (i = 0; i < n; i++) {
        checksum = ((checksum ^ scratch[i]) * 16777619UL) & 0xFFFFFFFFUL;
      }
    } else {
      checksum = image_crc32c(checksum, scratch, n);
    }
    pos += n;
  }
  if (checksum != expected) {
    st = DS_ERR_INVALID;
    goto fail;
  }
  /* Retain the index and optional filter, including any format-permitted gap.
   */
  meta_len = t->index_len;
  if (t->filter_len != 0) {
    meta_len = t->filter_off + t->filter_len - t->index_off;
  }
  if (source->max_metadata_bytes != 0 &&
      meta_len > source->max_metadata_bytes) {
    st = DS_ERR_OVERFLOW;
    goto fail;
  }
  r = (struct ds_sstable_reader *)ds_request_array(&st, context, 1, sizeof(*r));
  if (st != DS_OK) {
    goto fail;
  }
  DS_RESET_OBJECT(struct ds_sstable_reader, *r);
  t->reader = r;
  r->context = context != NULL ? context : ds_default_context();
  r->source = *source;
  r->data_end = t->index_off;
  r->metadata_len = meta_len;
  r->lookup.context = context;
  r->metadata = (unsigned char *)ds_request_array(&st, context, meta_len, 1);
  if (st != DS_OK) {
    goto fail;
  }
  st = sst_source_read(source, t->index_off, r->metadata, meta_len);
  if (st == DS_OK) {
    st = sst_metadata(t);
  }
  if (st == DS_OK) {
    st = sst_load_filter(t, filter, context);
  }
  if (st == DS_OK) {
    return DS_OK;
  }
fail:
  ds_sstable_close(t);
  return st;
}

ds_status_t ds_sstable_close(ds_sstable_t *t) {
  struct ds_sstable_reader *r;
  ds_amq_t filter;
  if (t == NULL) {
    return DS_OK;
  }
  r = t->reader;
  if (r != NULL && r->lookup.busy) {
    return DS_ERR_STATE;
  }
  filter = t->amq;
  DS_RESET_OBJECT(ds_sstable_t, *t);
  ds_amq_destroy(&filter);
  if (r != NULL) {
    ds_sstable_iter_destroy(&r->lookup);
    ds_context_free(r->context, r->metadata);
    ds_context_free(r->context, r);
  }
  return DS_OK;
}

ds_status_t ds_sstable_set_key_hash(ds_sstable_t *t,
                                    const ds_sstable_key_hash_t *hash) {
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  if (hash == NULL || hash->hash == NULL) {
    t->key_hash.hash = NULL;
    t->key_hash.user = NULL;
  } else {
    t->key_hash = *hash;
  }
  return DS_OK;
}

/* the filter can be trusted: bytewise keys, or a keyed filter with its
 * key hash attached */
static bool sst_filter_usable(const ds_sstable_t *t) {
  return t->cmp.id == 0 || (t->keyed && t->key_hash.hash != NULL);
}

bool ds_sstable_has_filter(const ds_sstable_t *t) {
  if (!sst_is_open(t) || !sst_filter_usable(t)) {
    return false;
  }
  return t->filter_kind == DS_SSTABLE_FILTER_BLOOM ||
         (t->filter_kind == DS_SSTABLE_FILTER_AMQ && t->amq.ops != NULL);
}

ds_status_t ds_sstable_open(ds_sstable_t *t, const void *data, size_t len) {
  return ds_sstable_open_cmp(t, data, len, NULL);
}

size_t ds_sstable_entries(const ds_sstable_t *t) {
  return t == NULL ? 0 : t->entries;
}

size_t ds_sstable_blocks(const ds_sstable_t *t) {
  size_t n;
  size_t e;
  ds_sstable_t v;
  if (!sst_is_open(t)) {
    return 0;
  }
  sst_index_view(t, &v);
  if (!sst_block_restarts(&v, v.index_off, v.index_len, v.len, &n, &e)) {
    return 0;
  }
  return n;
}

bool ds_sstable_may_contain(const ds_sstable_t *t, const void *key,
                            size_t key_len) {
  const unsigned char *f;
  size_t k;
  size_t bits;
  unsigned long h;
  unsigned long delta;
  size_t j;
  if (!sst_is_open(t) || !sst_filter_usable(t) ||
      (key == NULL && key_len != 0) || !DS_OCTETS_FIT(key, key_len)) {
    return true;
  }
  if (t->filter_kind == DS_SSTABLE_FILTER_AMQ) {
    return t->amq.ops == NULL ||
           ds_amq_contains(&t->amq,
                           sst_hash_for(true, t->keyed ? &t->key_hash : NULL,
                                        (const unsigned char *)key, key_len));
  }
  if (t->filter_kind != DS_SSTABLE_FILTER_BLOOM || t->filter_len < 2) {
    return true;
  }
  f = sst_filter_bytes(t);
  k = f[0];
  bits = (t->filter_len - 1) * 8;
  h = sst_hash_for(false, t->keyed ? &t->key_hash : NULL,
                   (const unsigned char *)key, key_len);
  delta = ((h >> 17) | (h << 15)) & 0xFFFFFFFFUL;
  for (j = 0; j < k; j++) {
    size_t bit = (size_t)(h % (unsigned long)bits);
    if ((f[1 + bit / 8] & (1U << (bit % 8))) == 0) {
      return false;
    }
    h = (h + delta) & 0xFFFFFFFFUL;
  }
  return true;
}

/* one entry at *pos (< end): shared, the unshared bytes, the value */
typedef struct sst_entry {
  size_t shared;
  const unsigned char *rest;
  size_t rest_len;
  const unsigned char *value;
  size_t value_len;
  bool tombstone;
} sst_entry_t;

static bool sst_entry(const ds_sstable_t *t, size_t end, size_t *pos,
                      sst_entry_t *e) {
  unsigned long sh;
  unsigned long un;
  unsigned long vf;
  if (!sst_get_varint(t->data, end, pos, &sh) ||
      !sst_get_varint(t->data, end, pos, &un) ||
      !sst_get_varint(t->data, end, pos, &vf)) {
    return false;
  }
  if ((unsigned long)(size_t)sh != sh || un > (unsigned long)(end - *pos) ||
      (vf >> 1) > (unsigned long)(end - *pos - (size_t)un)) {
    return false;
  }
  e->shared = (size_t)sh;
  e->rest = t->data + *pos;
  e->rest_len = (size_t)un;
  e->value = t->data + *pos + (size_t)un;
  e->value_len = (size_t)(vf >> 1);
  e->tombstone = (vf & 1UL) != 0;
  *pos += (size_t)un + (size_t)(vf >> 1);
  return true;
}

/* index of the first restart whose (full) key is >= key, in a block whose
 * restarts start at r; returns count when all keys are smaller */
static size_t sst_restart_lower(const ds_sstable_t *t, size_t r, size_t count,
                                size_t block_off, size_t entries_end,
                                const unsigned char *key, size_t key_len,
                                bool *bad) {
  size_t lo = 0;
  size_t hi = count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    size_t pos;
    sst_entry_t e;
    if (!sst_at(block_off, image_get32(t->data + r + 4 * mid), entries_end,
                &pos) ||
        !sst_entry(t, entries_end, &pos, &e) || e.shared != 0) {
      *bad = true;
      return count;
    }
    if (sst_cmp(&t->cmp, e.rest, e.rest_len, key, key_len) < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

/* the data block of index entry number i, given the index's restart array
 * at r and its entries end: lies in [0, index_off), at least 4 bytes */
static bool sst_index_block(const ds_sstable_t *t, size_t r, size_t end,
                            size_t i, size_t *out_off, size_t *out_size,
                            sst_entry_t *out_entry) {
  size_t pos;
  size_t vp;
  size_t vend;
  sst_entry_t e;
  unsigned long off;
  unsigned long size;
  if (!sst_at(t->index_off, image_get32(t->data + r + 4 * i), end, &pos) ||
      !sst_entry(t, end, &pos, &e) || e.shared != 0) {
    return false;
  }
  vp = (size_t)(e.value - t->data);
  vend = vp + e.value_len;
  if (!sst_get_varint(t->data, vend, &vp, &off) ||
      !sst_get_varint(t->data, vend, &vp, &size) ||
      (unsigned long)(size_t)off != off || (unsigned long)(size_t)size != size ||
      !sst_range((size_t)off, (size_t)size, sst_data_end(t)) || size < 4) {
    return false;
  }
  *out_off = (size_t)off;
  *out_size = (size_t)size;
  if (out_entry != NULL) {
    *out_entry = e;
  }
  return true;
}

/* the data block (offset, size) that may hold key: DS_NOT_FOUND when key is
 * past the last block */
static ds_status_t sst_find_block(const ds_sstable_t *t,
                                  const unsigned char *key, size_t key_len,
                                  size_t *out_index, size_t *out_off,
                                  size_t *out_size) {
  size_t n;
  size_t end;
  size_t i;
  bool bad = false;
  ds_sstable_t v;
  sst_index_view(t, &v);
  t = &v;
  if (!sst_block_restarts(t, t->index_off, t->index_len, t->len, &n, &end)) {
    return DS_ERR_INVALID;
  }
  i = sst_restart_lower(t, end, n, t->index_off, end, key, key_len, &bad);
  if (bad) {
    return DS_ERR_INVALID;
  }
  if (i == n) {
    return DS_NOT_FOUND;
  }
  if (!sst_index_block(t, end, end, i, out_off, out_size, NULL)) {
    return DS_ERR_INVALID;
  }
  *out_index = i;
  return DS_OK;
}

/* ---- iterator
 * ---------------------------------------------------------------
 */

ds_status_t ds_sstable_iter_init(ds_sstable_iter_t *it, const ds_sstable_t *t,
                                 ds_context_t *context) {
  if (it == NULL || t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_sstable_iter_t, *it);
  it->table = t;
  it->context = context != NULL ? context : ds_default_context();
  return DS_OK;
}

ds_status_t ds_sstable_iter_destroy(ds_sstable_iter_t *it) {
  if (it == NULL) {
    return DS_OK;
  }
  if (it->busy) {
    return DS_ERR_STATE;
  }
  it->busy = true;
  it->valid = false;
  ds_context_free(it->context, it->key);
  ds_context_free(it->context, it->block_data);
  DS_RESET_OBJECT(ds_sstable_iter_t, *it);
  return DS_OK;
}

bool ds_sstable_iter_valid(const ds_sstable_iter_t *it) {
  return it != NULL && it->valid;
}

static void sst_iter_view(const ds_sstable_iter_t *it, ds_sstable_t *v) {
  *v = *it->table;
  if (v->reader != NULL) {
    v->data = it->block_data;
    v->len = it->block_cap;
    v->index_off = it->block_cap;
    v->reader = NULL;
  }
}

/* Read a block and return a local parser view. On failure no current entry. */
static ds_status_t sst_iter_read(ds_sstable_iter_t *it, size_t off,
                                 size_t size, ds_sstable_t *v,
                                 size_t *local_off) {
  const ds_sstable_t *t = it->table;
  it->valid = false;
  if (t->reader != NULL) {
    ds_status_t st;
    if (t->reader->source.max_block_bytes != 0 &&
        size > t->reader->source.max_block_bytes) {
      return DS_ERR_OVERFLOW;
    }
    if (size > it->block_cap) {
      void *p = ds_request_resize(&st, it->context, it->block_data, 0, size, 1);
      if (st != DS_OK) {
        return st;
      }
      it->block_data = (unsigned char *)p;
      it->block_cap = size;
    }
    st = sst_source_read(&t->reader->source, off, it->block_data, size);
    if (st != DS_OK) {
      return st;
    }
    *local_off = 0;
  } else {
    *local_off = off;
  }
  sst_iter_view(it, v);
  return DS_OK;
}

/* decode the entry at it->pos into the iterator */
static ds_status_t sst_iter_load(ds_sstable_iter_t *it) {
  sst_entry_t e;
  size_t pos = it->pos;
  size_t need;
  ds_sstable_t view;
  const ds_sstable_t *t = &view;
  sst_iter_view(it, &view);
  if (!sst_entry(t, it->block_len, &pos, &e) || e.shared > it->key_len ||
      !ds_size_add(e.shared, e.rest_len, &need) ||
      !ds_size_add(need, 1, &need)) {
    it->valid = false;
    return DS_ERR_INVALID;
  }
  if (need > it->key_cap) {
    size_t nc = need <= ((size_t)-1) / 2 ? need * 2 : need;
    ds_status_t st;
    void *q = ds_request_resize(&st, it->context, it->key, e.shared, nc, 1);
    if (st != DS_OK) {
      it->valid = false;
      return st;
    }
    it->key = (unsigned char *)q;
    it->key_cap = nc;
  }
  if (e.rest_len > 0) {
    memcpy(it->key + e.shared, e.rest, e.rest_len);
  }
  it->key_len = e.shared + e.rest_len;
  it->value = e.value;
  it->value_len = e.value_len;
  it->tombstone = e.tombstone;
  it->pos = pos;
  it->valid = true;
  return DS_OK;
}

/* position at the first entry of data block b or a later one (a loop, so
 * that runs of empty blocks cost no stack) */
static ds_status_t sst_iter_block(ds_sstable_iter_t *it, size_t b) {
  ds_sstable_t index;
  const ds_sstable_t *t = &index;
  size_t n, end;
  sst_index_view(it->table, &index);
  if (!sst_block_restarts(t, t->index_off, t->index_len, t->len, &n, &end)) {
    it->valid = false;
    return DS_ERR_INVALID;
  }
  for (; b < n; b++) {
    size_t off, size, rc, ee, local;
    ds_sstable_t block;
    ds_status_t st;
    if (!sst_index_block(t, end, end, b, &off, &size, NULL)) {
      it->valid = false;
      return DS_ERR_INVALID;
    }
    st = sst_iter_read(it, off, size, &block, &local);
    if (st != DS_OK) {
      return st;
    }
    if (!sst_block_restarts(&block, local, size, block.index_off, &rc, &ee)) {
      return DS_ERR_INVALID;
    }
    it->block = b;
    it->block_off = off;
    it->block_len = ee;
    it->pos = local;
    it->key_len = 0;
    if (it->pos < ee) {
      return sst_iter_load(it);
    }
  }
  it->valid = false;
  return DS_OK;
}

static ds_status_t sst_iter_next(ds_sstable_iter_t *it) {
  if (!it->valid) {
    return DS_OK;
  }
  if (it->pos >= it->block_len) {
    return sst_iter_block(it, it->block + 1);
  }
  return sst_iter_load(it);
}

static ds_status_t sst_iter_seek(ds_sstable_iter_t *it, const void *key,
                                 size_t key_len) {
  const ds_sstable_t *t;
  ds_sstable_t view;
  size_t local;
  size_t b;
  size_t off;
  size_t size;
  size_t rc;
  size_t ee;
  size_t i;
  bool bad = false;
  ds_status_t st;
  t = it->table;
  st = sst_find_block(t, (const unsigned char *)key, key_len, &b, &off, &size);
  if (st == DS_NOT_FOUND) {
    return DS_OK; /* past the end */
  }
  if (st != DS_OK) {
    return st;
  }
  st = sst_iter_read(it, off, size, &view, &local);
  if (st != DS_OK) {
    return st;
  }
  t = &view;
  if (!sst_block_restarts(t, local, size, t->index_off, &rc, &ee)) {
    return DS_ERR_INVALID;
  }
  /* the last restart below key, then scan */
  i = sst_restart_lower(t, ee, rc, local, ee, (const unsigned char *)key,
                        key_len, &bad);
  if (bad) {
    return DS_ERR_INVALID;
  }
  it->block = b;
  it->block_off = off;
  it->block_len = ee;
  it->key_len = 0;
  if (i == 0) {
    it->pos = local;
  } else if (!sst_at(local, image_get32(t->data + ee + 4 * (i - 1)), ee,
                     &it->pos)) {
    return DS_ERR_INVALID;
  }
  if (it->pos >= ee) {
    return sst_iter_block(it, b + 1);
  }
  st = sst_iter_load(it);
  while (st == DS_OK && it->valid &&
         sst_cmp(&t->cmp, it->key, it->key_len, (const unsigned char *)key,
                 key_len) < 0) {
    st = sst_iter_next(it);
  }
  return st;
}

static ds_status_t sst_position(ds_sstable_iter_t *it, const void *key,
                                size_t key_len, bool exact, bool staged) {
  ds_stage_t arg;
  ds_status_t st;
  if (key == NULL && key_len != 0) {
    return DS_ERR_NULL;
  }
  if (!staged && !DS_OCTETS_FIT(key, key_len)) {
    return DS_ERR_RANGE;
  }
  if (exact && !ds_sstable_may_contain(it->table, key, key_len)) {
    return DS_NOT_FOUND;
  }
  /* A direct argument can refer to this cursor's decoded key or block.
   * In an LSM the caller already staged it once for all input tables. */
  if (!staged) {
    st = ds_stage_copy(&arg, it->context, true, key, key_len, NULL, 0);
    if (st != DS_OK) {
      return st;
    }
    key = arg.key;
  }
  st = sst_iter_seek(it, key, key_len);
  if (exact && st == DS_OK &&
      (!it->valid || sst_cmp(&it->table->cmp, it->key, it->key_len,
                             (const unsigned char *)key, key_len) != 0)) {
    st = DS_NOT_FOUND;
  }
  if (!staged) {
    ds_stage_release(&arg);
  }
  return st;
}

typedef enum sst_action {
  SST_FIRST,
  SST_NEXT,
  SST_SEEK,
  SST_GET,
  SST_SEEK_STAGED,
  SST_GET_STAGED
} sst_action_t;

/* Hold the guard across filter, read, comparison and allocator callbacks.
 * A rejected nested operation leaves the outer cursor entirely alone. */
static ds_status_t sst_move(ds_sstable_iter_t *it, sst_action_t action,
                            const void *key, size_t key_len) {
  ds_status_t st;
  if (it == NULL) {
    return DS_ERR_NULL;
  }
  if (it->busy) {
    return DS_ERR_STATE;
  }
  it->busy = true;
  if (!sst_is_open(it->table)) {
    st = DS_ERR_STATE;
  } else if (action == SST_NEXT) {
    st = sst_iter_next(it);
  } else {
    it->valid = false;
    if (action == SST_FIRST) {
      st = sst_iter_block(it, 0);
    } else {
      st = sst_position(it, key, key_len,
                        action == SST_GET || action == SST_GET_STAGED,
                        action == SST_SEEK_STAGED || action == SST_GET_STAGED);
    }
  }
  if (st != DS_OK) {
    it->valid = false;
  }
  it->error = st;
  it->busy = false;
  return st;
}

ds_status_t ds_sstable_iter_first(ds_sstable_iter_t *it) {
  return sst_move(it, SST_FIRST, NULL, 0);
}

ds_status_t ds_sstable_iter_next(ds_sstable_iter_t *it) {
  return sst_move(it, SST_NEXT, NULL, 0);
}

ds_status_t ds_sstable_iter_seek(ds_sstable_iter_t *it, const void *key,
                                 size_t key_len) {
  return sst_move(it, SST_SEEK, key, key_len);
}

ds_status_t ds_sstable_iter_get(ds_sstable_iter_t *it, const void *key,
                                size_t key_len) {
  return sst_move(it, SST_GET, key, key_len);
}

static ds_status_t sst_lookup(const ds_sstable_t *t, const void *key,
                              size_t key_len, const unsigned char **out_value,
                              size_t *out_value_len, bool *out_tombstone,
                              ds_context_t *context, bool staged) {
  ds_sstable_iter_t local;
  ds_sstable_iter_t *it;
  ds_status_t st;
  if (!sst_is_open(t) || (key == NULL && key_len > 0)) {
    return DS_ERR_NULL;
  }
  if (t->reader != NULL) {
    it = &t->reader->lookup;
    if (it->busy) {
      return DS_ERR_STATE;
    }
    it->table = t; /* an owning handle may have moved since the last get */
  } else {
    it = &local;
    st = ds_sstable_iter_init(it, t, context);
    if (st != DS_OK) {
      return st;
    }
  }
  st = sst_move(it, staged ? SST_GET_STAGED : SST_GET, key, key_len);
  if (st == DS_OK) {
    if (out_value != NULL) {
      *out_value = it->value;
    }
    if (out_value_len != NULL) {
      *out_value_len = it->value_len;
    }
    if (out_tombstone != NULL) {
      *out_tombstone = it->tombstone;
    }
  }
  if (t->reader == NULL) {
    ds_sstable_iter_destroy(it);
  }
  return st;
}

ds_status_t ds_sstable_get(const ds_sstable_t *t, const void *key,
                           size_t key_len, const unsigned char **out_value,
                           size_t *out_value_len, bool *out_tombstone,
                           ds_context_t *context) {
  return sst_lookup(t, key, key_len, out_value, out_value_len, out_tombstone,
                    context, false);
}

ds_status_t ds_sstable_get_staged(const ds_sstable_t *t, const void *key,
                                  size_t key_len,
                                  const unsigned char **out_value,
                                  size_t *out_value_len, bool *out_tombstone,
                                  ds_context_t *context) {
  return sst_lookup(t, key, key_len, out_value, out_value_len, out_tombstone,
                    context, true);
}

ds_status_t ds_sstable_seek_staged(ds_sstable_iter_t *it, const void *key,
                                   size_t key_len) {
  return sst_move(it, SST_SEEK_STAGED, key, key_len);
}

/* ---- verification
 * -----------------------------------------------------------
 */

typedef struct sst_keybuf {
  unsigned char *p;
  size_t len;
  size_t cap;
} sst_keybuf_t;

/* k = prefix[0 .. shared) + rest; a NULL prefix keeps k's own first
 * shared bytes (safe across the reallocation) */
static ds_status_t sst_keybuf_set(ds_context_t *ctx, sst_keybuf_t *k,
                                  const unsigned char *prefix, size_t shared,
                                  const unsigned char *rest, size_t rest_len) {
  size_t need;
  if ((prefix == NULL && shared > k->len) ||
      !ds_size_add(shared, rest_len, &need) || !ds_size_add(need, 1, &need)) {
    return DS_ERR_INVALID;
  }
  if (need > k->cap) {
    ds_status_t st;
    void *q = ds_request_resize(&st, ctx, k->p, prefix == NULL ? shared : 0,
                                need, 1);
    if (st != DS_OK) {
      return st;
    }
    k->p = (unsigned char *)q;
    k->cap = need;
  }
  if (prefix != NULL && shared > 0) {
    memcpy(k->p, prefix, shared);
  }
  if (rest_len > 0) {
    memcpy(k->p + shared, rest, rest_len);
  }
  k->len = shared + rest_len;
  return DS_OK;
}

/* walk one data block: restart points, prefix sharing, strict key order
 * (continuing from *prev), entry count */
static ds_status_t sst_verify_block(const ds_sstable_t *t, size_t off,
                                    size_t size, bool check_filter,
                                    const ds_sstable_t *filter_table,
                                    sst_keybuf_t *prev, sst_keybuf_t *cur,
                                    bool *have_prev, size_t *count,
                                    ds_context_t *ctx) {
  size_t rc;
  size_t ee;
  size_t pos;
  size_t ridx = 0;
  ds_status_t st;
  if (!sst_block_restarts(t, off, size, t->index_off, &rc, &ee) || ee <= off ||
      rc == 0) {
    return DS_ERR_INVALID; /* the builder writes no empty blocks */
  }
  cur->len = 0;
  for (pos = off; pos < ee;) {
    sst_entry_t e;
    size_t at = pos - off;
    bool restart =
        ridx < rc && image_get32(t->data + ee + 4 * ridx) == (unsigned long)at;
    if (!sst_entry(t, ee, &pos, &e)) {
      return DS_ERR_INVALID;
    }
    if ((at == 0 && !restart) || (restart && e.shared != 0) ||
        e.shared > cur->len) {
      return DS_ERR_INVALID;
    }
    if (restart) {
      ridx++;
    }
    /* cur still holds the previous key of this block: build the new one */
    st = sst_keybuf_set(ctx, cur, NULL, e.shared, e.rest, e.rest_len);
    if (st != DS_OK) {
      return st;
    }
    if (*have_prev &&
        sst_cmp(&t->cmp, prev->p, prev->len, cur->p, cur->len) >= 0) {
      return DS_ERR_INVALID;
    }
    if (check_filter &&
        !ds_sstable_may_contain(filter_table, cur->p, cur->len)) {
      return DS_ERR_INVALID;
    }
    st = sst_keybuf_set(ctx, prev, cur->p, cur->len, NULL, 0);
    if (st != DS_OK) {
      return st;
    }
    *have_prev = true;
    (*count)++;
  }
  /* every restart offset must have named an entry start, in order */
  return ridx == rc ? DS_OK : DS_ERR_INVALID;
}

static size_t sst_footer_len(const ds_sstable_t *t) {
  return t->version == 1   ? SST_FOOTER_V1
         : t->version == 2 ? SST_FOOTER_V2
                           : SST_FOOTER_V3;
}

ds_status_t ds_sstable_verify(const ds_sstable_t *table, bool check_filter,
                              ds_context_t *context) {
  ds_sstable_t tv,
      index; /* the table, with its AMQ filter loaded if need be */
  const ds_sstable_t *t = &tv;
  bool loaded = false;
  ds_sstable_iter_t reader;
  size_t n;
  size_t end;
  size_t i;
  size_t ipos;
  size_t expect = 0;
  size_t count = 0;
  bool have_prev = false;
  sst_keybuf_t prev;
  sst_keybuf_t cur;
  ds_status_t st = DS_OK;
  if (!sst_is_open(table)) {
    return DS_ERR_NULL;
  }
  tv = *table;
  sst_index_view(t, &index);
  if (!sst_block_restarts(&index, index.index_off, index.index_len, index.len,
                          &n, &end) ||
      t->len < sst_footer_len(t)) {
    return DS_ERR_INVALID;
  }
  /* the builder writes the filter right after the index and the footer
   * right after the filter */
  if (t->filter_off != t->index_off + t->index_len ||
      t->filter_off + t->filter_len != t->len - sst_footer_len(t)) {
    return DS_ERR_INVALID;
  }
  /* an AMQ filter is checked by loading it, where this platform can */
  if (t->filter_kind == DS_SSTABLE_FILTER_AMQ && t->amq.ops == NULL) {
    st = ds_amq_load(&tv.amq, sst_filter_bytes(t), t->filter_len, context);
    if (st == DS_OK) {
      loaded = true;
    } else if (st == DS_ERR_UNSUPPORTED) {
      st = DS_OK;
    } else {
      return st;
    }
  }
  DS_RESET_OBJECT(sst_keybuf_t, prev);
  DS_RESET_OBJECT(sst_keybuf_t, cur);
  (void)ds_sstable_iter_init(&reader, t, context);
  ipos = index.index_off;
  for (i = 0; i < n && st == DS_OK; i++) {
    size_t off;
    size_t size;
    sst_entry_t e;
    size_t epos = ipos;
    /* index restarts name the index entries in order, and the entries
     * tile the index */
    if (image_get32(index.data + end + 4 * i) !=
            (unsigned long)(ipos - index.index_off) ||
        !sst_index_block(&index, end, end, i, &off, &size, &e) ||
        !sst_entry(&index, end, &epos, &e)) {
      st = DS_ERR_INVALID;
      break;
    }
    {
      size_t vp = (size_t)(e.value - index.data);
      size_t vend = vp + e.value_len;
      unsigned long a;
      unsigned long z;
      if (!sst_get_varint(index.data, vend, &vp, &a) ||
          !sst_get_varint(index.data, vend, &vp, &z) || vp != vend) {
        st = DS_ERR_INVALID;
        break;
      }
    }
    ipos = epos;
    /* data blocks tile [0, index_off) in index order */
    if (off != expect) {
      st = DS_ERR_INVALID;
      break;
    }
    expect = off + size;
    {
      ds_sstable_t block;
      size_t local;
      st = sst_iter_read(&reader, off, size, &block, &local);
      if (st == DS_OK) {
        st = sst_verify_block(&block, local, size, check_filter, t, &prev,
                              &cur, &have_prev, &count, context);
      }
    }
    /* the index key is the block's last key */
    if (st == DS_OK &&
        (e.rest_len != prev.len ||
         (e.rest_len > 0 && memcmp(e.rest, prev.p, e.rest_len) != 0))) {
      st = DS_ERR_INVALID;
    }
  }
  if (st == DS_OK &&
      (ipos != end || expect != t->index_off || count != t->entries)) {
    st = DS_ERR_INVALID;
  }
  ds_sstable_iter_destroy(&reader);
  ds_context_free(context, prev.p);
  ds_context_free(context, cur.p);
  if (loaded) {
    ds_amq_destroy(&tv.amq);
  }
  return st;
}

/* ---- merge
 * ------------------------------------------------------------------
 */

ds_status_t ds_sstable_merge(const ds_sstable_t *tables, size_t n,
                             bool drop_tombstones, size_t block_size,
                             size_t restart_interval, size_t bits_per_key,
                             unsigned char **out, size_t *out_len,
                             ds_context_t *context) {
  ds_sstable_options_t o;
  ds_sstable_options_init(&o);
  o.block_size = block_size;
  o.restart_interval = restart_interval;
  o.bits_per_key = bits_per_key;
  return ds_sstable_merge_opts(tables, n, drop_tombstones, &o, out, out_len,
                               context);
}

static bool sst_same_cmp(const ds_sstable_comparator_t *a,
                         const ds_sstable_comparator_t *b) {
  return a->id == b->id && a->compare == b->compare;
}

/* Each tournament slot owns its input cursor. Equal keys go to the
 * newest table (lowest player index). Only the winner ever advances. */
static int sst_heads(const void *a, const void *b, void *user) {
  const ds_sstable_iter_t *x = (const ds_sstable_iter_t *)a;
  const ds_sstable_iter_t *y = (const ds_sstable_iter_t *)b;
  return sst_cmp((const ds_sstable_comparator_t *)user, x->key, x->key_len,
                 y->key, y->key_len);
}

static ds_status_t sst_merge_records(ds_sstable_builder_t *b,
                                     ds_sstable_writer_t *w,
                                     const ds_sstable_t *tables, size_t n,
                                     bool drop_tombstones) {
  ds_tournament_t tree;
  ds_tournament_config_t cfg;
  ds_sstable_iter_t *it;
  sst_keybuf_t deleted = {0};
  const unsigned char *last = NULL;
  size_t last_len = 0, previous = 0, live = 0;
  ds_status_t st;
  if (n == 0) {
    return DS_OK;
  }
  cfg.players = n;
  cfg.elem_size = sizeof(*it);
  cfg.compare = sst_heads;
  cfg.user = &b->cmp;
  cfg.kind = DS_TOURNAMENT_LOSER;
  st = ds_tournament_init(&tree, &cfg, b->context);
  if (st != DS_OK) {
    return st;
  }
  while (live < n && st == DS_OK) {
    it = (ds_sstable_iter_t *)ds_tournament_slot(&tree, live);
    st = ds_sstable_iter_init(it, &tables[live], b->context);
    if (st == DS_OK) {
      st = ds_sstable_iter_first(it);
      ds_tournament_set_alive(&tree, live, it->valid);
      live++;
    }
  }
  if (st == DS_OK) {
    ds_tournament_build(&tree);
  }
  while (st == DS_OK) {
    size_t i = ds_tournament_winner(&tree);
    int order;
    if (i == DS_TOURNAMENT_NONE) {
      break;
    }
    it = (ds_sstable_iter_t *)ds_tournament_slot(&tree, i);
    order = last == NULL ? -1 : sst_cmp(&b->cmp, last, last_len,
                                         it->key, it->key_len);
    if (order > 0 || (order == 0 && i <= previous)) {
      st = DS_ERR_INVALID;
      break;
    }
    if (order < 0) {
      if (it->tombstone && drop_tombstones) {
        /* No entry in the output. Retain the key separately to suppress
         * every older value, including a different equivalent spelling. */
        st = sst_keybuf_set(b->context, &deleted, NULL, 0,
                            it->key, it->key_len);
        last = deleted.p;
        last_len = deleted.len;
      } else {
        st = sst_add(b, w, it->key, it->key_len, it->value,
                     it->tombstone ? 0 : it->value_len, it->tombstone);
        last = b->last_key;
        last_len = b->last_len;
      }
    }
    previous = i;
    if (st == DS_OK) {
      st = ds_sstable_iter_next(it);
      if (st == DS_OK) {
        ds_tournament_set_alive(&tree, i, it->valid);
        ds_tournament_replay(&tree, i);
      }
    }
  }
  ds_context_free(b->context, deleted.p);
  while (live != 0) {
    live--;
    it = (ds_sstable_iter_t *)ds_tournament_slot(&tree, live);
    ds_sstable_iter_destroy(it);
  }
  ds_tournament_destroy(&tree);
  return st;
}

static ds_status_t sst_merge(const ds_sstable_t *tables, size_t n,
                             bool drop_tombstones,
                             const ds_sstable_options_t *options,
                             const ds_sstable_sink_t *sink,
                             unsigned char **out, size_t *out_len,
                             ds_context_t *context) {
  ds_sstable_writer_t writer;
  ds_sstable_writer_t *w = sink == NULL ? NULL : &writer;
  ds_sstable_builder_t *b = &writer.builder;
  ds_sstable_options_t o;
  size_t i;
  ds_status_t st;
  if ((n != 0 && tables == NULL) || out_len == NULL ||
      (sink == NULL && out == NULL) || (sink != NULL && sink->write == NULL)) {
    return DS_ERR_NULL;
  }
  if (n > (size_t)-1 / sizeof(*tables) ||
      ds_tournament_buffer_size(n, sizeof(ds_sstable_iter_t)) == 0) {
    return DS_ERR_OVERFLOW;
  }
  if (options == NULL) {
    ds_sstable_options_init(&o);
  } else {
    o = *options;
  }
  for (i = 0; i < n; i++) {
    if (!sst_is_open(&tables[i])) {
      return DS_ERR_STATE;
    }
    if (o.comparator != NULL && !sst_same_cmp(o.comparator, &tables[i].cmp)) {
      return DS_ERR_INVALID;
    }
    if (i == 0) {
      o.comparator = &tables[0].cmp;
    }
  }
  st = ds_sstable_builder_init_opts(b, &o, context);
  if (st != DS_OK) {
    return st;
  }
  if (w != NULL) {
    w->sink = *sink;
    w->crc = 0;
    w->written = 0;
    w->busy = true;
  }
  st = sst_merge_records(b, w, tables, n, drop_tombstones);
  if (st == DS_OK) {
    st = sst_finish(b, w, out, out_len);
  }
  ds_sstable_builder_destroy(b);
  return st;
}

ds_status_t ds_sstable_merge_opts(const ds_sstable_t *tables, size_t n,
                                  bool drop_tombstones,
                                  const ds_sstable_options_t *options,
                                  unsigned char **out, size_t *out_len,
                                  ds_context_t *context) {
  return sst_merge(tables, n, drop_tombstones, options, NULL, out, out_len,
                   context);
}

ds_status_t ds_sstable_merge_to(const ds_sstable_t *tables, size_t n,
                                bool drop_tombstones,
                                const ds_sstable_options_t *options,
                                const ds_sstable_sink_t *sink, size_t *out_len,
                                ds_context_t *context) {
  if (sink == NULL) {
    return DS_ERR_NULL;
  }
  return sst_merge(tables, n, drop_tombstones, options, sink, NULL, out_len,
                   context);
}

static ds_status_t sst_step(ds_iter_t *it, bool reverse, ds_iter_item_t *item) {
  ds_sstable_iter_t *cursor = (ds_sstable_iter_t *)it->user;
  ds_status_t st;
  (void)reverse;
  st = item->index == 0 ? ds_sstable_iter_first(cursor)
                        : ds_sstable_iter_next(cursor);
  if (st != DS_OK) {
    return st;
  }
  if (!ds_sstable_iter_valid(cursor)) {
    return DS_STOP;
  }
  item->node = cursor;
  item->key = cursor->key;
  item->key_size = cursor->key_len;
  item->value = cursor->value;
  item->value_size = cursor->value_len;
  return DS_OK;
}

ds_status_t ds_sstable_as_iter(ds_sstable_iter_t *cursor, ds_iter_t *it) {
  if (cursor == NULL) {
    return DS_ERR_NULL;
  }
  if (cursor->busy || !sst_is_open(cursor->table)) {
    return DS_ERR_STATE;
  }
  return ds_iter_init(it, cursor->table, cursor, sst_step, NULL, 0, 0);
}
