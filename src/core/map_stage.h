#ifndef DS_INTERNAL_MAP_STAGE_H
#define DS_INTERNAL_MAP_STAGE_H

#include <dsa/core/stage.h>
#include <string.h>

/* A fixed map reserves an extra entry outside the slots used for probing,
 * compaction or displacement. An argument can point into a live entry even
 * when the key and value together exceed the inline staging buffer. */
static ds_status_t ds_map_stage(ds_stage_t *stage, ds_context_t *context,
                                bool fixed, size_t scratch, unsigned char *keys,
                                unsigned char *values, const void *key,
                                size_t key_size, const void *value,
                                size_t value_size) {
  if (key == NULL) {
    return DS_ERR_NULL;
  }
  if (!fixed) {
    return ds_stage_copy(stage, context, true, key, key_size, value, value_size);
  }
  stage->block = NULL;
  stage->context = context;
  stage->key = memcpy(keys + scratch * key_size, key, key_size);
  stage->value = NULL;
  if (value != NULL && value_size != 0) {
    stage->value = memcpy(values + scratch * value_size, value, value_size);
  }
  return DS_OK;
}

#endif /* DS_INTERNAL_MAP_STAGE_H */
