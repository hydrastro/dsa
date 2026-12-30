#include "core/requests.h"
#include <dsa/core/checked.h>
#include <dsa/core/context.h>
#include <string.h>

#ifndef DS_NO_DEFAULT_HEAP
#include <stdlib.h>

static void *ctx_default_alloc(size_t size, void *user) {
  (void)user;
  return malloc(size);
}
static void *ctx_default_calloc(size_t count, size_t size, void *user) {
  (void)user;
  return calloc(count, size);
}
static void *ctx_default_realloc(void *ptr, size_t size, void *user) {
  (void)user;
  return realloc(ptr, size);
}
static void ctx_default_free(void *ptr, void *user) {
  (void)user;
  free(ptr);
}

#define CTX_CALLBACKS ctx_default_alloc, ctx_default_calloc, \
                      ctx_default_realloc, ctx_default_free
#define CTX_RESOURCE DS_RESOURCE_HEAP
#else
#define CTX_CALLBACKS NULL, NULL, NULL, NULL
#define CTX_RESOURCE 0U
#endif

/* A new context never inherits mutations of the process default. */
#define CTX_INIT(options)                                                     \
  { CTX_CALLBACKS, NULL,                                                     \
    {NULL, {DS_OK, NULL, NULL, NULL, NULL, 0UL, NULL,                        \
            DS_ERROR_UNCLASSIFIED, NULL, 0}},                                \
    NULL, NULL, (options), CTX_RESOURCE }

void ds_reporter_init(ds_reporter_t *reporter, ds_diagnostic_sink_t *sink) {
  if (reporter != NULL) {
    ds_error_clear(&reporter->last_error);
    reporter->sink = sink;
  }
}

void ds_context_init(ds_context_t *context) {
  static const ds_context_t initial = CTX_INIT(0U);
  if (context != NULL) {
    *context = initial;
  }
}

ds_context_t *ds_default_context(void) {
  static ds_context_t context = CTX_INIT(DS_CONTEXT_NO_LAST_ERROR);
  return &context;
}

void ds_context_set_reporter_provider(ds_context_t *context,
                                      ds_reporter_fn provider, void *user) {
  if (context == NULL) {
    context = ds_default_context();
  }
  context->reporter_provider = provider;
  context->reporter_user = user;
}

void ds_context_set_diagnostic_sink(ds_context_t *context,
                                    ds_diagnostic_sink_t *sink) {
  if (context == NULL) {
    context = ds_default_context();
  }
  context->reporter.sink = sink;
}

ds_status_t ds_context_check_allocator(const ds_context_t *context) {
  if (context == NULL) {
    context = ds_default_context();
  }
  return context->alloc != NULL && context->free != NULL
             ? DS_OK : DS_ERR_UNSUPPORTED;
}

static ds_status_t ctx_owner(ds_context_t *context) {
  if (context->alloc == NULL) {
    return DS_CONTEXT_ERROR(context, DS_ERR_UNSUPPORTED,
                            "ds.alloc/alloc_unsupported", "context",
                            "Allocator callback is unavailable");
  }
  if (context->free == NULL) {
    return DS_CONTEXT_ERROR(context, DS_ERR_UNSUPPORTED,
                            "ds.alloc/free_unsupported", "context",
                            "Release callback is unavailable");
  }
  return DS_OK;
}

void *ds_context_alloc(ds_context_t *context, size_t size) {
  void *memory;
  if (context == NULL) {
    context = ds_default_context();
  }
  if (ctx_owner(context) != DS_OK) {
    return NULL;
  }
  memory = context->alloc(size, context->user);
  if (memory == NULL && size != 0) {
    DS_CONTEXT_ERROR(context, DS_ERR_ALLOC, "ds.alloc/alloc_failed",
                     "context", "Memory allocation failed");
  }
  return memory;
}

static bool ctx_bytes(ds_context_t *context, size_t count, size_t size,
                      size_t *out) {
  if (!ds_size_mul(count, size, out)) {
    DS_CONTEXT_ERROR(context, DS_ERR_OVERFLOW, "ds.alloc/size_overflow",
                     "context", "Allocation size overflows size_t");
    return false;
  }
  return true;
}

void *ds_context_alloc_array(ds_context_t *context, size_t count, size_t size) {
  size_t bytes;
  if (!ctx_bytes(context, count, size, &bytes)) {
    return NULL;
  }
  return ds_context_alloc(context, bytes);
}

void *ds_context_alloc_array_extra(ds_context_t *context, size_t count,
                                   size_t extra, size_t size) {
  size_t total;
  if (!ds_size_add(count, extra, &total)) {
    DS_CONTEXT_ERROR(context, DS_ERR_OVERFLOW, "ds.alloc/size_overflow",
                     "context", "Element count overflows size_t");
    return NULL;
  }
  return ds_context_alloc_array(context, total, size);
}

void *ds_context_alloc_matrix(ds_context_t *context, size_t rows,
                              size_t columns, size_t size) {
  size_t count;
  if (!ctx_bytes(context, rows, columns, &count)) {
    return NULL;
  }
  return ds_context_alloc_array(context, count, size);
}

void *ds_context_calloc(ds_context_t *context, size_t count, size_t size) {
  void *memory;
  size_t bytes;
  if (context == NULL) {
    context = ds_default_context();
  }
  if (!ctx_bytes(context, count, size, &bytes)) {
    return NULL;
  }
  if (context->calloc == NULL) {
    memory = ds_context_alloc(context, bytes);
    if (memory != NULL && bytes != 0) {
      memset(memory, 0, bytes);
    }
    return memory;
  }
  if (ctx_owner(context) != DS_OK) {
    return NULL;
  }
  memory = context->calloc(count, size, context->user);
  if (memory == NULL && bytes != 0) {
    DS_CONTEXT_ERROR(context, DS_ERR_ALLOC, "ds.alloc/calloc_failed",
                     "context", "Memory allocation failed");
  }
  return memory;
}

void *ds_context_realloc(ds_context_t *context, void *ptr, size_t size) {
  void *memory;
  if (context == NULL) {
    context = ds_default_context();
  }
  if (ctx_owner(context) != DS_OK) {
    return NULL;
  }
  if (context->realloc == NULL) {
    DS_CONTEXT_ERROR(context, DS_ERR_UNSUPPORTED, "ds.alloc/realloc_unsupported",
                     "context", "Allocator callback is unavailable");
    return NULL;
  }
  memory = context->realloc(ptr, size, context->user);
  if (memory == NULL && size != 0) {
    DS_CONTEXT_ERROR(context, DS_ERR_ALLOC, "ds.alloc/realloc_failed",
                     "context", "Memory allocation failed");
  }
  return memory;
}

void *ds_context_resize(ds_context_t *context, void *ptr, size_t used,
                        size_t size) {
  void *next;
  if (size == 0) {
    ds_context_free(context, ptr);
    return NULL;
  }
  if (ptr == NULL) {
    return ds_context_alloc(context, size);
  }
  if (context == NULL) {
    context = ds_default_context();
  }
  if ((context->resource & DS_RESOURCE_REALLOC) != 0 &&
      context->realloc != NULL) {
    return ds_context_realloc(context, ptr, size);
  }
  if (context->free == NULL) {
    DS_CONTEXT_ERROR(context, DS_ERR_UNSUPPORTED, "ds.alloc/free_unsupported",
                     "context", "Release callback is unavailable");
    return NULL;
  }
  next = ds_context_alloc(context, size);
  if (next != NULL) {
    if (used != 0) {
      memcpy(next, ptr, used < size ? used : size);
    }
    ds_context_free(context, ptr);
  }
  return next;
}

void *ds_context_resize_array(ds_context_t *context, void *ptr, size_t used,
                              size_t count, size_t size) {
  size_t live;
  size_t bytes;
  if (!ctx_bytes(context, count, size, &bytes) ||
      !ctx_bytes(context, used, size, &live)) {
    return NULL;
  }
  return ds_context_resize(context, ptr, live, bytes);
}

ds_status_t ds_context_free(ds_context_t *context, void *ptr) {
  if (ptr == NULL) {
    return DS_OK;
  }
  if (context == NULL) {
    context = ds_default_context();
  }
  if (context->free == NULL) {
    return DS_CONTEXT_ERROR(context, DS_ERR_UNSUPPORTED,
                            "ds.alloc/free_unsupported", "context",
                            "Release callback is unavailable");
  }
  context->free(ptr, context->user);
  return DS_OK;
}

ds_status_t ds_context_try_resize(ds_context_t *context, void *ptr,
                                  size_t used, size_t count, size_t size,
                                  void **out) {
  size_t bytes, live;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (!ctx_bytes(context, count, size, &bytes) ||
      !ctx_bytes(context, used, size, &live)) {
    return DS_ERR_OVERFLOW;
  }
  if (bytes == 0) {
    return ds_context_free(context, ptr);
  }
  if (context == NULL) {
    context = ds_default_context();
  }
  if (ctx_owner(context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  *out = ds_context_resize(context, ptr, live, bytes);
  return *out != NULL ? DS_OK : DS_ERR_ALLOC;
}

ds_status_t ds_context_try_alloc(ds_context_t *context, size_t count,
                                 size_t size, void **out) {
  return ds_context_try_resize(context, NULL, 0, count, size, out);
}

ds_status_t ds_context_try_calloc(ds_context_t *context, size_t count,
                                  size_t size, void **out) {
  size_t bytes;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (!ctx_bytes(context, count, size, &bytes)) {
    return DS_ERR_OVERFLOW;
  }
  if (bytes == 0) {
    return DS_OK;
  }
  if (context == NULL) {
    context = ds_default_context();
  }
  if (ctx_owner(context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  *out = ds_context_calloc(context, count, size);
  return *out != NULL ? DS_OK : DS_ERR_ALLOC;
}

void *ds_request_array(ds_status_t *status, ds_context_t *ctx,
                       size_t count, size_t width) {
  void *memory;
  if (count == 0 || width == 0) {
    count = width = 1;
  }
  *status = ds_context_try_alloc(ctx, count, width, &memory);
  return memory;
}

void *ds_request_zeroed(ds_status_t *status, ds_context_t *ctx,
                        size_t count, size_t width) {
  void *memory;
  if (count == 0 || width == 0) {
    count = width = 1;
  }
  *status = ds_context_try_calloc(ctx, count, width, &memory);
  return memory;
}

void *ds_request_extra(ds_status_t *status, ds_context_t *ctx,
                       size_t count, size_t extra, size_t width) {
  size_t total;
  if (!ds_size_add(count, extra, &total)) {
    *status = DS_CONTEXT_ERROR(ctx, DS_ERR_OVERFLOW, "ds.alloc/size_overflow",
                               "context", "Element count overflows size_t");
    return NULL;
  }
  return ds_request_array(status, ctx, total, width);
}

void *ds_request_matrix(ds_status_t *status, ds_context_t *ctx,
                        size_t rows, size_t columns, size_t width) {
  size_t count;
  if (!ctx_bytes(ctx, rows, columns, &count)) {
    *status = DS_ERR_OVERFLOW;
    return NULL;
  }
  return ds_request_array(status, ctx, count, width);
}

void *ds_request_resize(ds_status_t *status, ds_context_t *ctx, void *ptr,
                        size_t used, size_t count, size_t width) {
  void *memory;
  if (count == 0 || width == 0) {
    *status = DS_CONTEXT_ERROR(ctx, DS_ERR_RANGE, "ds.alloc/empty_resize",
                               "context", "A nonempty block is required");
    return NULL;
  }
  *status = ds_context_try_resize(ctx, ptr, used, count, width, &memory);
  return memory;
}

static ds_reporter_t *ctx_reports(ds_context_t *context) {
  if (context == NULL) {
    context = ds_default_context();
  }
  if (context->reporter_provider != NULL) {
    return context->reporter_provider(context->reporter_user);
  }
  return &context->reporter;
}

static ds_error_t *ctx_error_slot(ds_context_t *context) {
  ds_reporter_t *reports;
  if (context == NULL) {
    context = ds_default_context();
  }
  if ((context->flags & DS_CONTEXT_NO_LAST_ERROR) != 0U) {
    return NULL;
  }
  reports = ctx_reports(context);
  return reports != NULL ? &reports->last_error : NULL;
}

void ds_context_clear_error(ds_context_t *context) {
  ds_error_clear(ctx_error_slot(context));
}

const ds_error_t *ds_context_last_error(const ds_context_t *context) {
  static const ds_error_t empty = {0};
  const ds_reporter_t *reports;
  if (context == NULL) {
    context = ds_default_context();
  }
  reports = context->reporter_provider != NULL
                ? context->reporter_provider(context->reporter_user)
                : &context->reporter;
  return reports != NULL ? &reports->last_error : &empty;
}

ds_status_t ds_context_record_error(ds_context_t *context,
                                    const ds_error_t *error) {
  ds_error_t *slot;
  if (error == NULL) {
    return DS_ERR_NULL;
  }
  slot = ctx_error_slot(context);
  if (slot != NULL) {
    *slot = *error;
  }
  return error->status;
}

ds_status_t ds_context_set_error(ds_context_t *context, ds_status_t status,
                                 const char *id, const char *module,
                                 const char *message, const char *file,
                                 unsigned long line, const char *function) {
  return ds_error_set(ctx_error_slot(context), status, id, module, message,
                      file, line, function);
}

ds_status_t ds_context_set_error_desc(ds_context_t *context,
                                      const ds_error_desc_t *desc,
                                      const char *file, unsigned long line,
                                      const char *function) {
  return ds_error_set_desc(ctx_error_slot(context), desc, file, line, function);
}

ds_status_t ds_context_emit_diagnostic(ds_context_t *context,
                                       const ds_diagnostic_desc_t *desc,
                                       const ds_diagnostic_arg_t *args,
                                       size_t arg_count, const char *file,
                                       unsigned long line, const char *function) {
  ds_reporter_t *reports;
  if (desc == NULL || (args == NULL && arg_count != 0)) {
    return DS_ERR_NULL;
  }
  if (desc->level < DS_DIAG_DEBUG || desc->level > DS_DIAG_EMERGENCY) {
    return DS_ERR_INVALID;
  }
  reports = ctx_reports(context);
  if (reports == NULL || reports->sink == NULL) {
    return DS_OK;
  }
  return ds_diagnostic_emit_desc(reports->sink, desc, args, arg_count,
                                 file, line, function);
}

unsigned int ds_context_resource(const ds_context_t *context) {
  if (context == NULL) {
    context = ds_default_context();
  }
  return context->resource;
}

void ds_context_set_resource(ds_context_t *context, unsigned int traits) {
  if (context == NULL) {
    context = ds_default_context();
  }
  context->resource = traits;
}

ds_status_t ds_context_require(const ds_context_t *context,
                               unsigned int required) {
  return (ds_context_resource(context) & required) == required
             ? DS_OK
             : DS_ERR_UNSUPPORTED;
}

bool ds_context_compatible(const ds_context_t *a, const ds_context_t *b) {
  if (a == NULL) {
    a = ds_default_context();
  }
  if (b == NULL) {
    b = ds_default_context();
  }
  return a == b || (a->alloc == b->alloc && a->calloc == b->calloc &&
                    a->realloc == b->realloc && a->free == b->free &&
                    a->user == b->user);
}
