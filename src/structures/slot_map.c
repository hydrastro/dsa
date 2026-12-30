#include "core/requests.h"
#include <dsa/structures/slot_map.h>
#include <string.h>

#define SLOT_MAP_SIZE_MAX ((size_t)-1)
#define SLOT_MAP_NONE SLOT_MAP_SIZE_MAX
#define SLOT_MAP_MIN_CAPACITY 8

static unsigned char *slot_map_value(const ds_slot_map_t *map, size_t dense) {
  return map->values + dense * map->elem_size;
}

/* Copy the incoming value while the old storage is still alive. */
static ds_status_t slot_map_set_capacity(ds_slot_map_t *map, size_t capacity,
                                         const void *stage) {
  ds_status_t alloc_status;
  ds_slot_map_slot_t *slots;
  size_t *dense;
  unsigned char *values;
  if (map->fixed) {
    return DS_ERR_OVERFLOW;
  }
  if (capacity > SLOT_MAP_SIZE_MAX / map->elem_size ||
      capacity > SLOT_MAP_SIZE_MAX / sizeof(ds_slot_map_slot_t)) {
    return DS_ERR_OVERFLOW;
  }
  dense = ds_request_array(
      &alloc_status, map->context, capacity, sizeof(*dense));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  slots = ds_request_array(
      &alloc_status, map->context, capacity, sizeof(*slots));
  if (alloc_status != DS_OK) {
    ds_context_free(map->context, dense);
    return alloc_status;
  }
  values = ds_request_array(
      &alloc_status, map->context, capacity, map->elem_size);
  if (alloc_status != DS_OK) {
    ds_context_free(map->context, dense);
    ds_context_free(map->context, slots);
    return alloc_status;
  }
  if (map->slot_count > 0) {
    memcpy(slots, map->slots, map->slot_count * sizeof(*slots));
  }
  if (map->size > 0) {
    memcpy(dense, map->dense_slot, map->size * sizeof(*dense));
    memcpy(values, map->values, map->size * map->elem_size);
  }
  if (stage != NULL) {
    memcpy(values + map->size * map->elem_size, stage, map->elem_size);
  }
  ds_context_free(map->context, map->values);
  ds_context_free(map->context, map->slots);
  ds_context_free(map->context, map->dense_slot);
  map->slots = slots;
  map->dense_slot = dense;
  map->values = values;
  map->capacity = capacity;
  return DS_OK;
}

/* Makes room for one more value and copies value (when given) to the dense
 * end. value may be one of the map's own: growth stages it in the new
 * block, and in place the dense end is free room. */
static ds_status_t slot_map_make_room(ds_slot_map_t *map, const void *value) {
  size_t capacity;
  if (map->free_head == SLOT_MAP_NONE && map->slot_count == map->capacity) {
    if (map->fixed) {
      return DS_ERR_OVERFLOW;
    }
    if (map->capacity < SLOT_MAP_MIN_CAPACITY) {
      capacity = SLOT_MAP_MIN_CAPACITY;
    } else if (map->capacity > SLOT_MAP_SIZE_MAX / 2) {
      return DS_ERR_OVERFLOW;
    } else {
      capacity = map->capacity * 2;
    }
    return slot_map_set_capacity(map, capacity, value);
  }
  if (value != NULL) {
    memcpy(slot_map_value(map, map->size), value, map->elem_size);
  }
  return DS_OK;
}

/* a free slot; slot_map_make_room has made sure there is one */
static size_t slot_map_acquire(ds_slot_map_t *map) {
  size_t slot;
  if (map->free_head != SLOT_MAP_NONE) {
    slot = map->free_head;
    map->free_head = map->slots[slot].index;
  } else {
    slot = map->slot_count++;
    map->slots[slot].generation = 0;
  }
  return slot;
}

static void slot_map_release(ds_slot_map_t *map, size_t slot) {
  map->slots[slot].generation++;
  if (map->slots[slot].generation == 0) {
    return; /* wrapped: retire the slot forever */
  }
  map->slots[slot].index = map->free_head;
  map->free_head = slot;
}

ds_status_t ds_slot_map_init(ds_slot_map_t *map, size_t elem_size,
                             ds_context_t *context) {
  if (map == NULL) {
    return DS_ERR_NULL;
  }
  if (elem_size == 0) {
    return DS_ERR_INVALID;
  }
  map->values = NULL;
  map->dense_slot = NULL;
  map->slots = NULL;
  map->size = 0;
  map->capacity = 0;
  map->slot_count = 0;
  map->free_head = SLOT_MAP_NONE;
  map->elem_size = elem_size;
  map->context = context != NULL ? context : ds_default_context();
  map->fixed = false;
  return DS_OK;
}

ds_status_t ds_slot_map_init_buffer(ds_slot_map_t *map, size_t elem_size,
                                    void *values, ds_slot_map_slot_t *slots,
                                    size_t *dense_slot, size_t capacity) {
  if (map == NULL || (capacity > 0 && (values == NULL || slots == NULL ||
                                       dense_slot == NULL))) {
    return DS_ERR_NULL;
  }
  if (elem_size == 0) {
    return DS_ERR_INVALID;
  }
  if (capacity > SLOT_MAP_SIZE_MAX / elem_size ||
      capacity > SLOT_MAP_SIZE_MAX / sizeof(*slots)) {
    return DS_ERR_OVERFLOW;
  }
  map->values = (unsigned char *)values;
  map->dense_slot = dense_slot;
  map->slots = slots;
  map->size = 0;
  map->capacity = capacity;
  map->slot_count = 0;
  map->free_head = SLOT_MAP_NONE;
  map->elem_size = elem_size;
  map->context = NULL;
  map->fixed = true;
  return DS_OK;
}

void ds_slot_map_destroy(ds_slot_map_t *map) {
  if (map == NULL) {
    return;
  }
  if (!map->fixed) {
    ds_context_free(map->context, map->values);
    ds_context_free(map->context, map->dense_slot);
    ds_context_free(map->context, map->slots);
    map->values = NULL;
    map->dense_slot = NULL;
    map->slots = NULL;
    map->capacity = 0;
  }
  map->size = 0;
  map->slot_count = 0;
  map->free_head = SLOT_MAP_NONE;
}

static void *slot_map_publish(ds_slot_map_t *map,
                              ds_slot_map_handle_t *out_handle) {
  size_t slot;
  size_t dense;
  slot = slot_map_acquire(map);
  map->slots[slot].generation++; /* even (free) -> odd (occupied) */
  dense = map->size++;
  map->slots[slot].index = dense;
  map->dense_slot[dense] = slot;
  if (out_handle != NULL) {
    out_handle->index = slot;
    out_handle->generation = map->slots[slot].generation;
  }
  return slot_map_value(map, dense);
}

void *ds_slot_map_emplace(ds_slot_map_t *map,
                          ds_slot_map_handle_t *out_handle) {
  if (map == NULL || slot_map_make_room(map, NULL) != DS_OK) {
    return NULL;
  }
  return slot_map_publish(map, out_handle);
}

ds_status_t ds_slot_map_insert(ds_slot_map_t *map, const void *value,
                               ds_slot_map_handle_t *out_handle) {
  ds_status_t st;
  if (map == NULL || value == NULL) {
    return DS_ERR_NULL;
  }
  st = slot_map_make_room(map, value);
  if (st == DS_OK) {
    (void)slot_map_publish(map, out_handle);
  }
  return st;
}

bool ds_slot_map_contains(const ds_slot_map_t *map,
                          ds_slot_map_handle_t handle) {
  unsigned long generation;
  if (handle.index >= map->slot_count) {
    return false;
  }
  generation = map->slots[handle.index].generation;
  return generation == handle.generation && (generation & 1UL) != 0;
}

void *ds_slot_map_get(ds_slot_map_t *map, ds_slot_map_handle_t handle) {
  if (!ds_slot_map_contains(map, handle)) {
    return NULL;
  }
  return slot_map_value(map, map->slots[handle.index].index);
}

ds_status_t ds_slot_map_remove(ds_slot_map_t *map, ds_slot_map_handle_t handle,
                               void *out) {
  size_t dense;
  size_t last;
  size_t moved_slot;
  if (!ds_slot_map_contains(map, handle)) {
    return DS_NOT_FOUND;
  }
  dense = map->slots[handle.index].index;
  if (out != NULL) {
    memcpy(out, slot_map_value(map, dense), map->elem_size);
  }
  last = map->size - 1;
  if (dense != last) {
    memcpy(slot_map_value(map, dense), slot_map_value(map, last),
           map->elem_size);
    moved_slot = map->dense_slot[last];
    map->dense_slot[dense] = moved_slot;
    map->slots[moved_slot].index = dense;
  }
  map->size--;
  slot_map_release(map, handle.index);
  return DS_OK;
}

void ds_slot_map_clear(ds_slot_map_t *map) {
  size_t i;
  for (i = 0; i < map->size; i++) {
    slot_map_release(map, map->dense_slot[i]);
  }
  map->size = 0;
}

ds_status_t ds_slot_map_reserve(ds_slot_map_t *map, size_t capacity) {
  if (capacity <= map->capacity) {
    return DS_OK;
  }
  return slot_map_set_capacity(map, capacity, NULL);
}

size_t ds_slot_map_size(const ds_slot_map_t *map) { return map->size; }

size_t ds_slot_map_capacity(const ds_slot_map_t *map) { return map->capacity; }

void *ds_slot_map_data(ds_slot_map_t *map) { return map->values; }

ds_status_t ds_slot_map_handle_at(const ds_slot_map_t *map, size_t dense_index,
                                  ds_slot_map_handle_t *out_handle) {
  size_t slot;
  if (out_handle == NULL) {
    return DS_ERR_NULL;
  }
  if (dense_index >= map->size) {
    return DS_ERR_RANGE;
  }
  slot = map->dense_slot[dense_index];
  out_handle->index = slot;
  out_handle->generation = map->slots[slot].generation;
  return DS_OK;
}
