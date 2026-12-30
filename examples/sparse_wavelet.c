/* Only a few device IDs occur in this window. Keep their original values
 * so that queries can use an ID straight from a packet. */
#include <dsa/core/allocators.h>
#include <dsa/structures/wavelet_tree.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  const size_t devices[] = {42, 65000, 42, 7, 42, 65000, 42};
  const size_t count = sizeof devices / sizeof devices[0];
  unsigned char storage[4096];
  ds_context_t context;
  ds_arena_t arena;
  ds_wavelet_tree_t *tree;
  ds_status_t status;
  size_t packets;
  size_t position;

  ds_context_init(&context);
  if (ds_arena_init(&arena, storage, sizeof storage) != DS_OK) {
    return EXIT_FAILURE;
  }
  if (ds_context_use_arena(&context, &arena) != DS_OK) {
    return EXIT_FAILURE;
  }

  /* ID 65535 is reserved. The arena also holds construction scratch space. */
  status = ds_wavelet_tree_create_context(devices, count, 65535, &context, &tree);
  if (status == DS_OK) {
    status = ds_wavelet_tree_rank_ex(tree, 42, count, &packets);
  }
  if (status == DS_OK) {
    /* Occurrences and positions are both zero-based. */
    status = ds_wavelet_tree_select_ex(tree, 65000, 1, &position);
  }
  if (status == DS_OK) {
    printf("Device 42 sent %lu packets. Device 65000 sent its second "
           "packet at index %lu.\n",
           (unsigned long)packets, (unsigned long)position);
  } else {
    fprintf(stderr, "Device lookup failed (%s)\n", ds_status_name(status));
  }
  ds_wavelet_tree_destroy(tree);
  ds_arena_destroy(&arena);
  return status == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
