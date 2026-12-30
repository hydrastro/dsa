#include "core/reset.h"
#include <dsa/core/allocators.h>
#include <dsa/core/checked.h>
#include <string.h>

#define DS_DEBUG_ALLOC_MAGIC 0x4453414cUL

/* padded to the strictest alignment, so that the block after it is
 * aligned as the backing block is */
typedef union ds_debug_header {
  struct {
    unsigned long magic;
    size_t size;
  } h;
  ds_max_align_t align;
} ds_debug_header_t;

static const ds_diagnostic_desc_t DS_DEBUG_ALLOC_BAD_FREE = {
    "ds.allocators/debug_bad_free", DS_DIAG_ERROR, "allocators",
    "debug allocator rejected a pointer with an invalid allocation header"};

void *ds_arena_alloc_aligned(ds_arena_t *arena, size_t size,
                             size_t alignment) {
  size_t start;
  size_t next;

  if (arena == NULL || size == 0U || arena->buffer == NULL ||
      !ds_size_is_pow2(alignment) || arena->offset > arena->capacity) {
    return NULL;
  }
  /* align the address itself, whatever the buffer's own alignment */
  if (!ds_size_add(arena->offset,
                   ds_ptr_padding(arena->buffer + arena->offset, alignment),
                   &start) ||
      !ds_size_add(start, size, &next) || next > arena->capacity) {
    return NULL;
  }
  arena->offset = next;
  return arena->buffer + start;
}

static void *arena_alloc(size_t size, void *user) {
  ds_arena_t *arena = (ds_arena_t *)user;
  if (arena == NULL) {
    return NULL;
  }
  return ds_arena_alloc_aligned(
      arena, size, arena->alignment != 0U ? arena->alignment : DS_MAX_ALIGN);
}

ds_status_t ds_arena_set_alignment(ds_arena_t *arena, size_t alignment) {
  if (arena == NULL) {
    return DS_ERR_NULL;
  }
  if (!ds_size_is_pow2(alignment)) {
    return DS_ERR_INVALID;
  }
  arena->alignment = alignment;
  return DS_OK;
}

static void *arena_calloc(size_t count, size_t size, void *user) {
  void *ptr;
  size_t total;

  if (size != 0U && count > ((size_t)-1) / size) {
    return NULL;
  }
  total = count * size;
  ptr = arena_alloc(total, user);
  if (ptr != NULL) {
    memset(ptr, 0, total);
  }
  return ptr;
}

static void *arena_realloc(void *ptr, size_t size, void *user) {
  (void)ptr;
  if (ptr != NULL) {
    return NULL;
  }
  return arena_alloc(size, user);
}

static void arena_free(void *ptr, void *user) {
  (void)ptr;
  (void)user;
}

ds_status_t ds_arena_init(ds_arena_t *arena, void *buffer, size_t capacity) {
  if (arena == NULL) {
    return DS_ERR_NULL;
  }
  if (capacity != 0 && buffer == NULL) {
    return DS_ERR_NULL;
  }
  arena->buffer = (unsigned char *)buffer;
  arena->capacity = capacity;
  arena->offset = 0U;
  arena->release = NULL;
  arena->release_user = NULL;
  arena->alignment = DS_MAX_ALIGN;
  return DS_OK;
}

ds_status_t ds_arena_create(ds_arena_t *arena, size_t capacity,
                            ds_context_t *context) {
  void *buffer;
  ds_status_t st;

  if (arena == NULL) {
    return DS_ERR_NULL;
  }
  ds_arena_init(arena, NULL, 0U);
  if (context == NULL) {
    context = ds_default_context();
  }
  st = ds_context_try_alloc(context, capacity, 1, &buffer);
  if (st != DS_OK) {
    return st;
  }
  ds_arena_init(arena, buffer, capacity);
  arena->release = context->free;
  arena->release_user = context->user;
  return DS_OK;
}

void ds_arena_destroy(ds_arena_t *arena) {
  if (arena == NULL) {
    return;
  }
  if (arena->release != NULL && arena->buffer != NULL) {
    arena->release(arena->buffer, arena->release_user);
  }
  ds_arena_init(arena, NULL, 0U);
}

void ds_arena_reset(ds_arena_t *arena) {
  if (arena != NULL) {
    arena->offset = 0U;
  }
}

size_t ds_arena_used(const ds_arena_t *arena) {
  return arena == NULL ? 0U : arena->offset;
}

size_t ds_arena_remaining(const ds_arena_t *arena) {
  if (arena == NULL || arena->offset > arena->capacity) {
    return 0U;
  }
  return arena->capacity - arena->offset;
}

ds_status_t ds_context_use_arena(ds_context_t *context, ds_arena_t *arena) {
  if (context == NULL || arena == NULL) {
    return DS_ERR_NULL;
  }
  if (!ds_size_is_pow2(arena->alignment) || arena->offset > arena->capacity ||
      (arena->capacity != 0 && arena->buffer == NULL)) {
    return DS_ERR_INVALID;
  }
  context->alloc = arena_alloc;
  context->calloc = arena_calloc;
  context->realloc = arena_realloc;
  context->free = arena_free;
  context->user = arena;
  context->resource = DS_RESOURCE_FALLIBLE | DS_RESOURCE_BOUNDED;
  return DS_OK;
}

/* The free list lives in caller storage, possibly a character array.
 * Only decode a link on a block known to be free. A live block may
 * contain any byte pattern, including an invalid pointer representation.
 * A one-byte hint avoids walking the list on most valid frees. */
static void pool_set_mark(const ds_pool_t *pool, unsigned char *block, int on) {
  if (pool->block_size > sizeof(ds_pool_free_node_t)) {
    block[sizeof(ds_pool_free_node_t)] = (unsigned char)(on ? 0xD5U : 0U);
  }
}

static int pool_has_mark(const ds_pool_t *pool, const unsigned char *block) {
  return pool->block_size == sizeof(ds_pool_free_node_t) ||
         block[sizeof(ds_pool_free_node_t)] == 0xD5U;
}

static ds_pool_free_node_t *pool_next(const ds_pool_free_node_t *node) {
  ds_pool_free_node_t link;
  memcpy(&link, node, sizeof(link));
  return link.next;
}

static void pool_push(ds_pool_t *pool, unsigned char *block) {
  ds_pool_free_node_t link;
  link.next = pool->free_list;
  memcpy(block, &link, sizeof(link));
  pool->free_list = (ds_pool_free_node_t *)(void *)block;
  pool_set_mark(pool, block, 1);
}

static void pool_build_free_list(ds_pool_t *pool) {
  size_t i;
  unsigned char *block;

  pool->free_list = NULL;
  for (i = 0U; i < pool->block_count; i++) {
    block = pool->buffer + (i * pool->block_size);
    pool_push(pool, block);
  }
}

static ds_status_t pool_stride(size_t block_size, size_t *alignment,
                               size_t *stride) {
  struct pool_probe {
    char byte;
    ds_pool_free_node_t link;
  };
  size_t link_alignment = offsetof(struct pool_probe, link);
  if (*alignment == 0U) {
    *alignment = DS_MAX_ALIGN;
  }
  if (!ds_size_is_pow2(*alignment)) {
    return DS_ERR_INVALID;
  }
  if (block_size < sizeof(ds_pool_free_node_t)) {
    block_size = sizeof(ds_pool_free_node_t);
  }
  /* blocks also hold free-list links: keep at least pointer alignment */
  if (*alignment < link_alignment) {
    *alignment = link_alignment;
  }
  return ds_size_align(block_size, *alignment, stride) ? DS_OK
                                                       : DS_ERR_OVERFLOW;
}

ds_status_t ds_pool_storage_size(size_t block_size, size_t block_count,
                                 size_t alignment, size_t *out_bytes) {
  size_t stride;
  ds_status_t st;
  if (out_bytes == NULL) {
    return DS_ERR_NULL;
  }
  st = pool_stride(block_size, &alignment, &stride);
  if (st != DS_OK) {
    return st;
  }
  if (block_count == 0) {
    *out_bytes = 0;
    return DS_OK;
  }
  /* worst-case padding before the first aligned block */
  return ds_size_mul_add(stride, block_count, alignment - 1U, out_bytes)
             ? DS_OK
             : DS_ERR_OVERFLOW;
}

ds_status_t ds_pool_init_buffer(ds_pool_t *pool, void *buffer,
                                size_t buffer_bytes, size_t block_size,
                                size_t alignment, size_t *out_count) {
  size_t stride, padding, usable;
  ds_status_t st;
  if (pool == NULL || (buffer == NULL && buffer_bytes != 0)) {
    return DS_ERR_NULL;
  }
  st = pool_stride(block_size, &alignment, &stride);
  if (st != DS_OK) {
    return st;
  }
  padding = buffer == NULL ? 0U : ds_ptr_padding(buffer, alignment);
  usable =
      buffer == NULL || buffer_bytes < padding ? 0U : buffer_bytes - padding;
  pool->base = (unsigned char *)buffer;
  pool->alignment = alignment;
  pool->buffer = usable < stride ? NULL : pool->base + padding;
  pool->block_size = stride;
  /* only whole aligned blocks inside the caller's bytes */
  pool->block_count = usable / stride;
  pool->available_count = pool->block_count;
  pool->release = NULL;
  pool->release_user = NULL;
  pool_build_free_list(pool);
  if (out_count != NULL) {
    *out_count = pool->block_count;
  }
  return DS_OK;
}

ds_status_t ds_pool_init_aligned(ds_pool_t *pool, void *buffer,
                                 size_t block_size, size_t block_count,
                                 size_t alignment) {
  size_t bytes;
  if (!ds_size_mul(block_size, block_count, &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  return ds_pool_init_buffer(pool, buffer, bytes, block_size, alignment, NULL);
}

ds_status_t ds_pool_init(ds_pool_t *pool, void *buffer, size_t block_size,
                         size_t block_count) {
  return ds_pool_init_aligned(pool, buffer, block_size, block_count, 0U);
}

ds_status_t ds_pool_create(ds_pool_t *pool, size_t block_size,
                           size_t block_count, ds_context_t *context) {
  void *buffer;
  size_t total, count;
  ds_status_t st;

  if (pool == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_pool_t, *pool);
  if (context == NULL) {
    context = ds_default_context();
  }
  st = ds_pool_storage_size(block_size, block_count, 0U, &total);
  if (st != DS_OK) {
    return st;
  }
  st = ds_context_try_alloc(context, total, 1, &buffer);
  if (st != DS_OK) {
    return st;
  }
  st = ds_pool_init_buffer(pool, buffer, total, block_size, 0U, &count);
  if (st != DS_OK) {
    ds_context_free(context, buffer);
    return st;
  }
  pool->release = context->free;
  pool->release_user = context->user;
  return DS_OK;
}

void ds_pool_destroy(ds_pool_t *pool) {
  if (pool == NULL) {
    return;
  }
  if (pool->release != NULL && pool->base != NULL) {
    pool->release(pool->base, pool->release_user);
  }
  DS_RESET_OBJECT(ds_pool_t, *pool);
}

size_t ds_pool_available(const ds_pool_t *pool) {
  return pool == NULL ? 0U : pool->available_count;
}

static int pool_owns_pointer(const ds_pool_t *pool, const void *ptr) {
  size_t offset;
  return pool != NULL && pool->block_size != 0U &&
         ds_ptr_offset(pool->buffer, pool->block_size * pool->block_count,
                       ptr, &offset) &&
         offset % pool->block_size == 0U;
}

static int pool_is_free_pointer(const ds_pool_t *pool, const void *ptr) {
  const ds_pool_free_node_t *node;

  if (pool == NULL || ptr == NULL) {
    return 0;
  }
  node = pool->free_list;
  while (node != NULL) {
    if ((const void *)node == ptr) {
      return 1;
    }
    node = pool_next(node);
  }
  return 0;
}

static void *pool_alloc(size_t size, void *user) {
  ds_pool_t *pool;
  ds_pool_free_node_t *node;

  pool = (ds_pool_t *)user;
  if (pool == NULL || size > pool->block_size || pool->free_list == NULL) {
    return NULL;
  }
  node = pool->free_list;
  pool->free_list = pool_next(node);
  if (pool->available_count != 0U) {
    pool->available_count--;
  }
  pool_set_mark(pool, (unsigned char *)(void *)node, 0);
  return node;
}

static void *pool_calloc(size_t count, size_t size, void *user) {
  void *ptr;
  size_t total;

  if (size != 0U && count > ((size_t)-1) / size) {
    return NULL;
  }
  total = count * size;
  ptr = pool_alloc(total, user);
  if (ptr != NULL) {
    memset(ptr, 0, total);
  }
  return ptr;
}

static void *pool_realloc(void *ptr, size_t size, void *user) {
  if (ptr == NULL) {
    return pool_alloc(size, user);
  }
  return NULL;
}

static void pool_free(void *ptr, void *user) {
  ds_pool_t *pool;

  if (ptr == NULL || user == NULL) {
    return;
  }
  pool = (ds_pool_t *)user;
  if (!pool_owns_pointer(pool, ptr) ||
      (pool_has_mark(pool, (const unsigned char *)ptr) &&
       pool_is_free_pointer(pool, ptr))) {
    return;
  }
  pool_push(pool, (unsigned char *)ptr);
  pool->available_count++;
}

ds_status_t ds_context_use_pool(ds_context_t *context, ds_pool_t *pool) {
  if (context == NULL || pool == NULL) {
    return DS_ERR_NULL;
  }
  if (pool->block_size == 0 || !ds_size_is_pow2(pool->alignment) ||
      (pool->block_count != 0 && pool->buffer == NULL)) {
    return DS_ERR_INVALID;
  }
  context->alloc = pool_alloc;
  context->calloc = pool_calloc;
  context->realloc = pool_realloc;
  context->free = pool_free;
  context->user = pool;
  context->resource = DS_RESOURCE_FREE | DS_RESOURCE_FALLIBLE |
                      DS_RESOURCE_BOUNDED | DS_RESOURCE_FIXED_BLOCK;
  return DS_OK;
}

static void *debug_alloc(size_t size, void *user) {
  ds_debug_allocator_t *debug;
  ds_debug_header_t *header;
  size_t total;

  debug = (ds_debug_allocator_t *)user;
  if (debug == NULL) {
    return NULL;
  }
  if (size > ((size_t)-1) - sizeof(*header)) {
    debug->stats.failed_allocations++;
    return NULL;
  }
  total = size + sizeof(*header);
  header = (ds_debug_header_t *)ds_context_alloc(debug->backing, total);
  if (header == NULL) {
    debug->stats.failed_allocations++;
    return NULL;
  }
  header->h.magic = DS_DEBUG_ALLOC_MAGIC;
  header->h.size = size;
  debug->stats.allocations++;
  debug->stats.bytes_live += size;
  debug->stats.bytes_total += size;
  if (debug->stats.bytes_live > debug->stats.bytes_peak) {
    debug->stats.bytes_peak = debug->stats.bytes_live;
  }
  return (void *)(header + 1);
}

static void *debug_calloc(size_t count, size_t size, void *user) {
  void *ptr;
  size_t total;

  if (size != 0U && count > ((size_t)-1) / size) {
    return NULL;
  }
  total = count * size;
  ptr = debug_alloc(total, user);
  if (ptr != NULL) {
    memset(ptr, 0, total);
  }
  return ptr;
}

static void debug_free(void *ptr, void *user) {
  ds_debug_allocator_t *debug;
  ds_debug_header_t *header;

  if (ptr == NULL || user == NULL) {
    return;
  }
  debug = (ds_debug_allocator_t *)user;
  header = ((ds_debug_header_t *)ptr) - 1;
  if (header->h.magic != DS_DEBUG_ALLOC_MAGIC) {
    debug->stats.failed_allocations++;
    ds_context_emit_diagnostic(debug->backing, &DS_DEBUG_ALLOC_BAD_FREE, NULL,
                               0U, __FILE__, (unsigned long)__LINE__,
                               DS_FUNCTION);
    return;
  }
  header->h.magic = 0UL;
  if (debug->stats.bytes_live >= header->h.size) {
    debug->stats.bytes_live -= header->h.size;
  } else {
    debug->stats.bytes_live = 0U;
  }
  debug->stats.frees++;
  ds_context_free(debug->backing, header);
}

static void *debug_realloc(void *ptr, size_t size, void *user) {
  ds_debug_allocator_t *debug;
  ds_debug_header_t *old_header;
  void *next;
  size_t copy_size;

  if (ptr == NULL) {
    return debug_alloc(size, user);
  }
  if (size == 0U) {
    debug_free(ptr, user);
    return NULL;
  }
  debug = (ds_debug_allocator_t *)user;
  old_header = ((ds_debug_header_t *)ptr) - 1;
  if (debug == NULL || old_header->h.magic != DS_DEBUG_ALLOC_MAGIC) {
    if (debug != NULL) {
      debug->stats.failed_allocations++;
      ds_context_emit_diagnostic(debug->backing, &DS_DEBUG_ALLOC_BAD_FREE,
                                 NULL, 0U, __FILE__, (unsigned long)__LINE__,
                                 DS_FUNCTION);
    }
    return NULL;
  }
  next = debug_alloc(size, user);
  if (next == NULL) {
    return NULL;
  }
  copy_size = old_header->h.size < size ? old_header->h.size : size;
  memcpy(next, ptr, copy_size);
  debug_free(ptr, user);
  debug->stats.reallocations++;
  return next;
}

/* ---- a context over allocator functions ---- */

typedef union functions_header {
  size_t size;
  ds_max_align_t align;
} functions_header_t;

static void *functions_alloc(size_t size, void *user) {
  ds_allocator_functions_t *functions = (ds_allocator_functions_t *)user;
  functions_header_t *header;
  size_t total;
  if (functions == NULL || functions->allocate == NULL ||
      !ds_size_add(size, sizeof(*header), &total)) {
    return NULL;
  }
  header = (functions_header_t *)functions->allocate(total);
  if (header == NULL) {
    return NULL;
  }
  header->size = size;
  return (void *)(header + 1);
}

static void *functions_calloc(size_t count, size_t size, void *user) {
  void *ptr;
  size_t total;
  if (!ds_size_mul(count, size, &total)) {
    return NULL;
  }
  ptr = functions_alloc(total, user);
  if (ptr != NULL) {
    memset(ptr, 0, total);
  }
  return ptr;
}

static void functions_free(void *ptr, void *user) {
  ds_allocator_functions_t *functions = (ds_allocator_functions_t *)user;
  if (ptr == NULL || functions == NULL || functions->release == NULL) {
    return;
  }
  functions->release((void *)((functions_header_t *)ptr - 1));
}

static void *functions_realloc(void *ptr, size_t size, void *user) {
  void *next;
  size_t old;
  if (ptr == NULL) {
    return functions_alloc(size, user);
  }
  old = ((const functions_header_t *)ptr - 1)->size;
  next = functions_alloc(size, user);
  if (next == NULL) {
    return NULL; /* the old block stays */
  }
  memcpy(next, ptr, old < size ? old : size);
  functions_free(ptr, user);
  return next;
}

ds_status_t ds_context_use_allocator_functions(
    ds_context_t *context, ds_allocator_functions_t *functions) {
  if (context == NULL || functions == NULL) {
    return DS_ERR_NULL;
  }
  if (functions->allocate == NULL || functions->release == NULL) {
    return DS_ERR_UNSUPPORTED;
  }
  context->alloc = functions_alloc;
  context->calloc = functions_calloc;
  context->realloc = functions_realloc;
  context->free = functions_free;
  context->user = functions;
  context->resource = DS_RESOURCE_HEAP;
  return DS_OK;
}

void ds_debug_allocator_init(ds_debug_allocator_t *debug,
                             ds_context_t *backing) {
  if (debug == NULL) {
    return;
  }
  debug->backing = backing != NULL ? backing : ds_default_context();
  DS_RESET_OBJECT(ds_debug_allocator_stats_t, debug->stats);
}

/* A debug allocator may itself be backed by another debug allocator.
 * Reject a cycle (including one formed by rebinding the destination). */
static const ds_context_t *debug_parent(const ds_context_t *ctx) {
  const ds_debug_allocator_t *debug;
  if (ctx == NULL || ctx->alloc != debug_alloc || ctx->user == NULL) {
    return NULL;
  }
  debug = (const ds_debug_allocator_t *)ctx->user;
  return debug->backing;
}

static bool debug_chain_valid(const ds_context_t *destination,
                              const ds_context_t *backing) {
  const ds_context_t *slow = backing;
  const ds_context_t *fast = backing;
  while (slow != NULL) {
    if (slow == destination) {
      return false;
    }
    slow = debug_parent(slow);
    fast = debug_parent(debug_parent(fast));
    if (slow != NULL && fast == slow) {
      return false;
    }
  }
  return true;
}

ds_status_t ds_context_use_debug_allocator(ds_context_t *context,
                                           ds_debug_allocator_t *debug) {
  if (context == NULL || debug == NULL) {
    return DS_ERR_NULL;
  }
  if (debug->backing == NULL) {
    return DS_ERR_INVALID;
  }
  if (!debug_chain_valid(context, debug->backing)) {
    return DS_ERR_INVALID;
  }
  if (ds_context_check_allocator(debug->backing) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  context->alloc = debug_alloc;
  context->calloc = debug_calloc;
  context->realloc = debug_realloc;
  context->free = debug_free;
  context->user = debug;
  context->resource = ds_context_resource(debug->backing);
  return DS_OK;
}

void ds_debug_allocator_get_stats(const ds_debug_allocator_t *debug,
                                  ds_debug_allocator_stats_t *out_stats) {
  if (out_stats == NULL) {
    return;
  }
  if (debug != NULL) {
    *out_stats = debug->stats;
  } else {
    DS_RESET_OBJECT(ds_debug_allocator_stats_t, *out_stats);
  }
}
