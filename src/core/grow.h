#ifndef DS_INTERNAL_GROW_H
#define DS_INTERNAL_GROW_H

#include <dsa/core/context.h>

/* Grow parallel arrays with a common capacity. Publish the new capacity
 * only when every field succeeds. On failure each pointer still addresses
 * at least the old extent, even if an earlier field has moved. */
typedef struct ds_growth {
  ds_context_t *context;
  size_t used;
  size_t count;
  ds_status_t status;
} ds_growth_t;

static void ds_growth_begin(ds_growth_t *g, ds_context_t *ctx,
                            size_t used, size_t count) {
  g->context = ctx;
  g->used = used;
  g->count = count;
  g->status = count < used || count == 0 ? DS_ERR_OVERFLOW : DS_OK;
}

static void *ds_growth_field(ds_growth_t *g, void *old, size_t width) {
  void *next;
  if (g->status != DS_OK) {
    return old;
  }
  if (width == 0 || g->count > (size_t)-1 / width) {
    g->status = DS_ERR_OVERFLOW;
    return old;
  }
  next = ds_context_resize(g->context, old, g->used * width, g->count * width);
  if (next == NULL) {
    g->status = DS_ERR_ALLOC;
    return old;
  }
  return next;
}

#endif
