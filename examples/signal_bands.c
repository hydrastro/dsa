/* Each threshold starts a new band. For a reading in between thresholds,
 * use the greatest threshold at or below it. The X-fast prefix index uses
 * Swiss tables and the Y-fast buckets use sorted arrays. */
#include <dsa_embedded.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char storage[16384];

static ds_status_t describe(const ds_yfast_t *bands, unsigned long reading) {
  unsigned long lower;
  const void *value;
  const char *label;
  ds_status_t status = ds_yfast_floor(bands, reading, &lower);
  if (status != DS_OK) {
    return status;
  }
  value = ds_yfast_find(bands, lower);
  if (value == NULL) {
    return DS_ERR_STATE;
  }
  memcpy(&label, value, sizeof label);
  printf("Reading %lu is %s (band starts at %lu)\n", reading, label, lower);
  return DS_OK;
}

int main(void) {
  static const unsigned long limits[] = {0, 40, 100, 180};
  static const char *const labels[] = {"quiet", "low", "normal", "high"};
  ds_context_t context;
  ds_arena_t arena;
  ds_yfast_t bands;
  ds_status_t status;
  size_t i;

  ds_context_init(&context);
  if (ds_arena_init(&arena, storage, sizeof storage) != DS_OK) {
    return EXIT_FAILURE;
  }
  if (ds_context_use_arena(&context, &arena) != DS_OK) {
    return EXIT_FAILURE;
  }
  status = ds_yfast_init_buckets(&bands, 8, sizeof labels[0],
                                 ds_map_swiss_ops(), ds_ordered_array_ops(),
                                 &context);
  if (status == DS_OK) {
    for (i = 0; i < sizeof limits / sizeof limits[0]; i++) {
      status = ds_yfast_insert(&bands, limits[i], &labels[i]);
      if (status != DS_OK) {
        break;
      }
    }
    if (status == DS_OK) {
      status = describe(&bands, 127);
    }
    ds_yfast_destroy(&bands);
  }
  ds_arena_destroy(&arena);
  if (status != DS_OK) {
    fprintf(stderr, "Band lookup failed (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
