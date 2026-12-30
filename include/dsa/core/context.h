#ifndef DS_CONTEXT_H
#define DS_CONTEXT_H

#include <dsa/core/diagnostic.h>
#include <dsa/core/error.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A context bundles an allocator (alloc/calloc/realloc/free + user), a
 * diagnostic sink and the last error recorded by operations using it.
 *
 * The process default starts with DS_CONTEXT_NO_LAST_ERROR. Operations
 * on otherwise independent objects do not race to write a global error.
 * Explicit contexts record errors. For concurrent use, give each worker
 * a context, disable writes or route reporting to worker-owned storage.
 * Set up shared contexts before use. Allocators and sinks must support
 * the concurrency of their callers. These options do not lock containers.
 * Keep allocation callbacks, their user state and resource
 * traits unchanged while allocations using them remain live.
 */
#define DS_CONTEXT_NO_LAST_ERROR 0x1u

/*
 * Resource traits: what the context's allocator can do. Structures that
 * grow by realloc, free individual nodes or transfer nodes between
 * containers depend on these, and a fixed pool or an arena is not a
 * general heap. ds_context_init normally describes the C heap.
 * A library built with DS_NO_DEFAULT_HEAP starts with no allocation
 * callbacks or traits. Bind an allocator before requesting storage.
 * The ds_context_use_* adapters (arena, pool, buddy, debug) set their
 * own traits. Describe custom functions with ds_context_set_resource.
 */
#define DS_RESOURCE_REALLOC 0x1u      /* resizes any live block */
#define DS_RESOURCE_FREE 0x2u         /* free returns memory for reuse */
#define DS_RESOURCE_FALLIBLE 0x4u     /* may return NULL */
#define DS_RESOURCE_BOUNDED 0x8u      /* fixed total capacity */
#define DS_RESOURCE_FIXED_BLOCK 0x10u /* one block size only */
#define DS_RESOURCE_HEAP                                                      \
  (DS_RESOURCE_REALLOC | DS_RESOURCE_FREE | DS_RESOURCE_FALLIBLE)

/* A reporter belongs to a worker, task or request. A provider can look
 * one up through the host's own scheduler or thread-local storage. Return
 * NULL to suppress reporting for an unbound worker. The provider must be
 * allocation-free, must not reenter DSA and must return stable storage. */
typedef struct ds_reporter {
  ds_diagnostic_sink_t *sink;
  ds_error_t last_error;
} ds_reporter_t;
typedef ds_reporter_t *(*ds_reporter_fn)(void *user);

void ds_reporter_init(ds_reporter_t *reporter, ds_diagnostic_sink_t *sink);

typedef struct ds_context {
  void *(*alloc)(size_t size, void *user);
  void *(*calloc)(size_t count, size_t size, void *user);
  void *(*realloc)(void *ptr, size_t size, void *user);
  void (*free)(void *ptr, void *user);
  void *user;
  ds_reporter_t reporter;
  ds_reporter_fn reporter_provider;
  void *reporter_user;
  unsigned int flags;
  unsigned int resource; /* DS_RESOURCE_* traits */
} ds_context_t;

void ds_context_init(ds_context_t *context);
ds_context_t *ds_default_context(void);
/* A provider replaces the built-in reporter for reads, writes and
 * diagnostic delivery. NULL restores the built-in reporter. The context
 * flag NO_LAST_ERROR disables recording and clearing for either route.
 * Set the built-in sink before sharing. Workers set their own sink when
 * initializing their reporter. */
void ds_context_set_reporter_provider(ds_context_t *context,
                                      ds_reporter_fn provider, void *user);
void ds_context_set_diagnostic_sink(ds_context_t *context,
                                    ds_diagnostic_sink_t *sink);
/* Nonzero allocation failures record the ds.alloc namespace as DS_ERR_ALLOC.
 * A missing required callback records DS_ERR_UNSUPPORTED. calloc checks
 * multiplication before allocating and falls back to alloc plus bytewise
 * clearing when calloc is absent. Recording respects NO_LAST_ERROR;
 * success and zero-size NULL results do not clear a prior error. No diagnostic
 * is emitted here, so reporting cannot recursively allocate through a sink.
 * realloc failure for a nonzero request leaves the original block owned by
 * the caller (custom allocators must honor that contract).
 */
/* A usable allocation owner has both alloc and free. A region allocator
 * can supply a no-op free. This probe does not allocate or report. */
ds_status_t ds_context_check_allocator(const ds_context_t *context);
/* Checked array operations return the cause directly, independent of
 * last_error. On failure *out is NULL and any old allocation stays live.
 * Pass a separate void * for the result. A zero-byte allocation succeeds
 * with NULL. A zero-byte resize releases the old allocation. */
ds_status_t ds_context_try_alloc(ds_context_t *context, size_t count,
                                 size_t size, void **out);
/* Like try_alloc, with bytewise zero initialization. */
ds_status_t ds_context_try_calloc(ds_context_t *context, size_t count,
                                  size_t size, void **out);
ds_status_t ds_context_try_resize(ds_context_t *context, void *ptr,
                                  size_t used, size_t count, size_t size,
                                  void **out);
void *ds_context_alloc(ds_context_t *context, size_t size);
/* Uninitialized storage for count elements. Like calloc, reports
 * DS_ERR_OVERFLOW without calling the allocator if count * size wraps. */
void *ds_context_alloc_array(ds_context_t *context, size_t count, size_t size);
/* Contiguous arrays with extra slots, or a rectangular row-major block.
 * Both the element count and the byte count are checked. Storage is
 * uninitialized. The size argument is the width of one element. */
void *ds_context_alloc_array_extra(ds_context_t *context, size_t count,
                                   size_t extra, size_t size);
void *ds_context_alloc_matrix(ds_context_t *context, size_t rows,
                              size_t columns, size_t size);
void *ds_context_calloc(ds_context_t *context, size_t count, size_t size);
void *ds_context_realloc(ds_context_t *context, void *ptr, size_t size);
/* Resize a block when the caller knows the length of its live prefix.
 * Preserve min(used, size) C bytes. For a live ptr, used must be within
 * the allocation. A NULL ptr requests a new block. Size zero releases
 * ptr and returns NULL. Nonzero failure leaves ptr untouched.
 * Without general realloc, allocate and copy before releasing the old
 * block. An arena retains that storage until reset. */
void *ds_context_resize(ds_context_t *context, void *ptr, size_t used,
                        size_t size);
/* Like resize, with used and count in elements of size bytes. Both
 * products are checked before any callback, including on shrink. An
 * overflow records DS_ERR_OVERFLOW and leaves the original block live. */
void *ds_context_resize_array(ds_context_t *context, void *ptr, size_t used,
                              size_t count, size_t size);
ds_status_t ds_context_free(ds_context_t *context, void *ptr);
/* the resource traits (NULL: the default context) */
unsigned int ds_context_resource(const ds_context_t *context);
void ds_context_set_resource(ds_context_t *context, unsigned int traits);
/* DS_OK when the context has every trait in `required`, else
 * DS_ERR_UNSUPPORTED */
ds_status_t ds_context_require(const ds_context_t *context,
                               unsigned int required);
/* true when memory allocated through one context may be resized and
 * released through the other: the same allocator functions and user
 * data (NULL is the default context). This is the condition for moving
 * nodes between containers; the contexts' error state and diagnostics
 * may differ. */
bool ds_context_compatible(const ds_context_t *a, const ds_context_t *b);
/* Record a borrowed error, including native metadata, in one operation.
 * Strings must outlive the recorded view. Returns error->status even
 * when recording is disabled. last_error always returns a non-NULL view,
 * with status DS_OK when a provider returns NULL. */
ds_status_t ds_context_record_error(ds_context_t *context,
                                    const ds_error_t *error);
void ds_context_clear_error(ds_context_t *context);
const ds_error_t *ds_context_last_error(const ds_context_t *context);
ds_status_t ds_context_set_error(ds_context_t *context, ds_status_t status,
                                 const char *id, const char *module,
                                 const char *message, const char *file,
                                 unsigned long line, const char *function);
ds_status_t ds_context_set_error_desc(ds_context_t *context,
                                      const ds_error_desc_t *desc,
                                      const char *file, unsigned long line,
                                      const char *function);
/* No configured sink is a successful no-op. A configured sink's error
 * is returned directly, without recursively reporting it. */
ds_status_t ds_context_emit_diagnostic(ds_context_t *context,
                                       const ds_diagnostic_desc_t *desc,
                                       const ds_diagnostic_arg_t *args,
                                       size_t arg_count, const char *file,
                                       unsigned long line, const char *function);

#define DS_CONTEXT_ERROR(ctx, status, id, module, message)                    \
  ds_context_set_error((ctx), (status), (id), (module), (message), __FILE__,  \
                       (unsigned long)__LINE__, DS_FUNCTION)

#define DS_CONTEXT_ERROR_DESC(ctx, desc)                                      \
  ds_context_set_error_desc((ctx), (desc), __FILE__, (unsigned long)__LINE__, \
                            DS_FUNCTION)

#define DS_CONTEXT_DIAG(ctx, desc, args, arg_count)                           \
  ds_context_emit_diagnostic((ctx), (desc), (args), (arg_count), __FILE__,    \
                             (unsigned long)__LINE__, DS_FUNCTION)

#ifdef __cplusplus
}
#endif

#endif /* DS_CONTEXT_H */
