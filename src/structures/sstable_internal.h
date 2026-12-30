#ifndef DS_INTERNAL_SSTABLE_H
#define DS_INTERNAL_SSTABLE_H

#include <dsa/core/checked.h>
#include <dsa/structures/sstable.h>

/* Record lengths have already passed the SSTable format limits. The low
 * bit of the tagged value length is the tombstone flag. It never changes
 * the number of octets in the varint. */
static size_t sst_varint_bytes(unsigned long n) {
  size_t bytes = 1;
  while (n >= 128UL) {
    n >>= 7;
    bytes++;
  }
  return bytes;
}

static size_t sst_entry_bytes(size_t shared, size_t key, size_t value) {
  return key - shared + value + sst_varint_bytes((unsigned long)shared) +
         sst_varint_bytes((unsigned long)(key - shared)) +
         sst_varint_bytes((unsigned long)value << 1);
}

/* Check before logging. Any record may begin a new block after compaction.
 * Reserve one restart, the restart count and space for the format fields. */
static bool sst_record_fits(size_t key, size_t value, size_t block_limit) {
  size_t need;
  if (value > DS_SSTABLE_MAX_LEN / 2 || !ds_size_add(key, value, &need) ||
      !ds_size_add(need, 64, &need) || need > DS_SSTABLE_MAX_LEN) {
    return false;
  }
  return block_limit == 0 || sst_entry_bytes(0, key, value) + 8 <= block_limit;
}

/* The LSM has already checked and stabilized the key for all tables. */
ds_status_t ds_sstable_seek_staged(ds_sstable_iter_t *it, const void *key,
                                   size_t key_len);
ds_status_t ds_sstable_get_staged(const ds_sstable_t *t, const void *key,
                                  size_t key_len,
                                  const unsigned char **out_value,
                                  size_t *out_value_len, bool *out_tombstone,
                                  ds_context_t *context);

#endif
