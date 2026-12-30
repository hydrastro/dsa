/* Stream an immutable catalog to a scratch file and read it by block.
 * Usage: sstable_reader OUTPUT.sst (replaces this example's output file).
 * Use a separate unpublished path for a new image. */
#include <dsa/structures/sstable.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct catalog_file {
  FILE *file;
  size_t bytes;
  size_t reads;
} catalog_file_t;

static ds_status_t append_catalog(void *user, const void *data, size_t count) {
  catalog_file_t *dest = (catalog_file_t *)user;
  return fwrite(data, 1, count, dest->file) == count ? DS_OK : DS_ERR_IO;
}

static ds_status_t read_catalog(void *user, size_t offset, void *out,
                                size_t count) {
  catalog_file_t *source = (catalog_file_t *)user;
  if (offset > (size_t)LONG_MAX) {
    return DS_ERR_OVERFLOW;
  }
  if (fseek(source->file, (long)offset, SEEK_SET) != 0 ||
      fread(out, 1, count, source->file) != count) {
    return DS_ERR_IO;
  }
  source->bytes += count;
  source->reads++;
  return DS_OK;
}

int main(int argc, char **argv) {
  ds_sstable_options_t options;
  ds_sstable_writer_t *writer = NULL;
  ds_sstable_sink_t sink;
  ds_sstable_source_t source;
  ds_sstable_t table = {0};
  ds_sstable_iter_t it = {0};
  catalog_file_t file = {0};
  size_t length = 0, i;
  ds_status_t st;
  char key[32], item[64];
  if (argc != 2) {
    fprintf(stderr, "usage: %s OUTPUT.sst\n", argv[0]);
    return EXIT_FAILURE;
  }
  file.file = fopen(argv[1], "wb+");
  if (file.file == NULL) {
    perror(argv[1]);
    return EXIT_FAILURE;
  }
  ds_sstable_options_init(&options);
  options.block_size = 256;
  options.restart_interval = 4;
  options.bits_per_key = 10;
  ds_sstable_sink_init(&sink);
  sink.write = append_catalog;
  sink.user = &file;
  sink.max_metadata_bytes = 4096;
  sink.max_block_bytes = 1024;
  st = ds_sstable_writer_create(&options, &sink, NULL, &writer);
  for (i = 0; i < 120 && st == DS_OK; i++) {
    sprintf(key, "book/%04lu", (unsigned long)i);
    sprintf(item, "Catalog entry %lu", (unsigned long)i);
    st = ds_sstable_writer_add(writer, key, strlen(key), item, strlen(item));
  }
  if (st == DS_OK) {
    st = ds_sstable_writer_finish(writer, &length);
  }
  ds_sstable_writer_destroy(writer);
  if (st == DS_OK && fflush(file.file) != 0) {
    st = DS_ERR_IO;
  }
  if (st != DS_OK) {
    goto done;
  }
  ds_sstable_source_init(&source);
  source.read = read_catalog;
  source.user = &file;
  source.length = length;
  source.max_metadata_bytes = sink.max_metadata_bytes;
  source.max_block_bytes = sink.max_block_bytes;
  st = ds_sstable_open_reader(&table, &source, NULL, NULL, NULL);
  if (st != DS_OK) {
    goto done;
  }
  printf("Opened %lu-byte catalog: %lu blocks, checksum streamed\n",
         (unsigned long)length, (unsigned long)ds_sstable_blocks(&table));
  file.bytes = file.reads = 0;
  st = ds_sstable_iter_init(&it, &table, NULL);
  if (st == DS_OK) {
    st = ds_sstable_iter_get(&it, "book/0042", 9);
  }
  if (st != DS_OK) {
    goto done;
  }
  printf("book/0042 = %.*s (%lu bytes read)\n", (int)it.value_len,
         (const char *)it.value, (unsigned long)file.bytes);
  st = ds_sstable_iter_seek(&it, "book/0117", 9);
  while (st == DS_OK && ds_sstable_iter_valid(&it)) {
    printf("%.*s: %.*s\n", (int)it.key_len, (const char *)it.key,
           (int)it.value_len, (const char *)it.value);
    st = ds_sstable_iter_next(&it);
  }
  /* Check the scratch image before distributing it. */
  if (st == DS_OK) {
    st = ds_sstable_verify(&table, true, NULL);
  }
done:
  ds_sstable_iter_destroy(&it);
  ds_sstable_close(&table);
  if (file.file != NULL && fclose(file.file) != 0 && st == DS_OK) {
    st = DS_ERR_IO;
  }
  if (st != DS_OK) {
    fprintf(stderr, "%s\n", ds_status_name(st));
  }
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
