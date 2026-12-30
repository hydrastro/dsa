#include <stdlib.h>
#include <dsa_embedded.h>
#include <stdio.h>

static unsigned char storage[2048];

int main(void) {
  ds_ptrie_config_t config;
  ds_arena_t arena;
  ds_context_t context;
  ds_ptrie_t *trie;
  ds_ptrie_version_t *root;
  ds_ptrie_version_t *v1 = NULL;
  ds_status_t st;
  void *value;

  ds_context_init(&context);
  if (ds_arena_init(&arena, storage, sizeof storage) != DS_OK) {
    return EXIT_FAILURE;
  }
  if (ds_context_use_arena(&context, &arena) != DS_OK) {
    return EXIT_FAILURE;
  }
  ds_ptrie_config_init(&config);
  config.context = &context;
  st = ds_ptrie_create_ex(&config, &trie);
  if (st != DS_OK) {
    goto done;
  }
  root = ds_ptrie_root(trie);
  st = ds_ptrie_insert_ex(trie, root, (const unsigned char *)"cat", 3U,
                          "animal", &v1);
  if (st != DS_OK) {
    goto done;
  }

  if (ds_ptrie_get(root, (const unsigned char *)"cat", 3U, &value) ==
      DS_NOT_FOUND) {
    puts("root does not contain cat");
  }
  st = ds_ptrie_get(v1, (const unsigned char *)"cat", 3U, &value);
  if (st == DS_OK) {
    printf("v1 cat=%s\n", (char *)value);
  }

done:
  if (st != DS_OK) {
    fprintf(stderr, "Trie operation failed (%s)\n", ds_status_name(st));
  }
  ds_ptrie_version_release(trie, v1);
  ds_ptrie_destroy(trie);
  ds_arena_destroy(&arena);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
