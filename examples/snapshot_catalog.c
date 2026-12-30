/* Export the current catalog into a fixed transfer buffer. A reader can
 * use the immutable image after the original LSM tree has been released. */
#include <dsa/structures/lsm_tree.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct transfer {
  unsigned char bytes[1024];
  size_t used;
} transfer_t;

static ds_status_t append(void *user, const void *data, size_t count) {
  transfer_t *dest = (transfer_t *)user;
  if (count > sizeof(dest->bytes) - dest->used) {
    return DS_ERR_OVERFLOW;
  }
  memcpy(dest->bytes + dest->used, data, count);
  dest->used += count;
  return DS_OK;
}

static ds_status_t collect(transfer_t *dest, size_t *length) {
  ds_lsm_t books;
  ds_sstable_sink_t sink;
  ds_status_t st = ds_lsm_init(&books, NULL);
  if (st != DS_OK) {
    return st;
  }
  st = ds_lsm_put(&books, "atlas", 5, "available", 9);
  if (st == DS_OK) {
    st = ds_lsm_put(&books, "almanac", 7, "available", 9);
  }
  if (st == DS_OK) {
    st = ds_lsm_flush(&books);
  }
  /* A newer value and a deletion still in the memtable. */
  if (st == DS_OK) {
    st = ds_lsm_put(&books, "atlas", 5, "reserved", 8);
  }
  if (st == DS_OK) {
    st = ds_lsm_delete(&books, "almanac", 7);
  }
  if (st == DS_OK) {
    ds_sstable_sink_init(&sink);
    sink.write = append;
    sink.user = dest;
    st = ds_lsm_export_sstable(&books, NULL, &sink, length);
  }
  ds_lsm_destroy(&books);
  return st;
}

int main(void) {
  transfer_t transfer;
  ds_sstable_t table = {0};
  size_t length, size;
  const unsigned char *value;
  ds_status_t st;
  transfer.used = 0;
  st = collect(&transfer, &length);
  if (st == DS_OK) {
    st = ds_sstable_open(&table, transfer.bytes, length);
  }
  if (st == DS_OK) {
    st = ds_sstable_get(&table, "atlas", 5, &value, &size, NULL, NULL);
  }
  if (st == DS_OK) {
    printf("Live books %lu, atlas %.*s\n",
           (unsigned long)ds_sstable_entries(&table), (int)size, (const char *)value);
  }
  ds_sstable_close(&table);
  if (st != DS_OK) {
    fprintf(stderr, "Snapshot failed (%s)\n", ds_status_name(st));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
