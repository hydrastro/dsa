/* A controller can keep using its current limits while preparing a revision.
 * The tree borrows the channel names and clones each limit into the arena. */
#include <dsa_embedded.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char storage[4096];

static int compare_name(void *a, void *b, void *user) {
  (void)user;
  return strcmp((const char *)a, (const char *)b);
}

static ds_status_t copy_limit(void *value, void *user, void **out) {
  int *limit;
  if (value == NULL || *(const int *)value < 0) {
    return DS_ERR_RANGE;
  }
  limit = (int *)ds_context_alloc((ds_context_t *)user, sizeof(*limit));
  if (limit == NULL) {
    return DS_ERR_ALLOC;
  }
  *limit = *(const int *)value;
  *out = limit;
  return DS_OK;
}

static void release_limit(void *value, void *user) {
  ds_context_free((ds_context_t *)user, value);
}

static ds_status_t revise(ds_prbt_t *tree) {
  ds_prbt_version_t *current = NULL, *revision = NULL;
  int limit = 80;
  void *before, *after;
  ds_status_t st;

  st = ds_prbt_insert_ex(tree, ds_prbt_root(tree), "fan", &limit, &current);
  if (st != DS_OK) {
    goto done;
  }
  limit = 65;
  st = ds_prbt_insert_ex(tree, current, "fan", &limit, &revision);
  /* A replacement returns DS_EXISTS and a new version. */
  if (st != DS_EXISTS) {
    if (st == DS_OK) {
      st = DS_ERR_STATE;
    }
    goto done;
  }
  st = ds_prbt_get(tree, current, "fan", &before);
  if (st == DS_OK) {
    st = ds_prbt_get(tree, revision, "fan", &after);
  }
  if (st == DS_OK) {
    printf("Fan limit changed from %d to %d\n", *(const int *)before,
           *(const int *)after);
  }
done:
  ds_prbt_version_release(tree, revision);
  ds_prbt_version_release(tree, current);
  return st;
}

int main(void) {
  ds_context_t context;
  ds_arena_t arena;
  ds_prbt_config_t config;
  ds_prbt_t *tree = NULL;
  ds_status_t st;

  ds_context_init(&context);
  if (ds_arena_init(&arena, storage, sizeof storage) != DS_OK) {
    return EXIT_FAILURE;
  }
  if (ds_context_use_arena(&context, &arena) != DS_OK) {
    return EXIT_FAILURE;
  }
  ds_prbt_config_init(&config);
  config.context = &context;
  config.compare = compare_name;
  config.clone_value_ex = copy_limit;
  config.destroy_value = release_limit;
  config.user = &context;
  st = ds_prbt_create_ex(&config, &tree);
  if (st == DS_OK) {
    st = revise(tree);
  }
  ds_prbt_destroy(tree);
  ds_arena_destroy(&arena);
  if (st != DS_OK) {
    fprintf(stderr, "Could not revise the fan limit (%s)\n",
            ds_status_name(st));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
