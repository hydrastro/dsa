#ifndef DS_CORE_REQUESTS_H
#define DS_CORE_REQUESTS_H

#include <dsa/core/context.h>

/* For code that needs a non-NULL pointer or a specific failure status.
 * The caller supplies a status slot. A zero-length array still gets an
 * address. Resizing here is for growth or compaction to a nonempty block,
 * never an implicit release. Use ds_context_try_resize for release to zero.
 * No lookup of last_error, which can be disabled or shared with a callback. */
void *ds_request_array(ds_status_t *status, ds_context_t *ctx,
                       size_t count, size_t width);
void *ds_request_zeroed(ds_status_t *status, ds_context_t *ctx,
                        size_t count, size_t width);
void *ds_request_extra(ds_status_t *status, ds_context_t *ctx,
                       size_t count, size_t extra, size_t width);
void *ds_request_matrix(ds_status_t *status, ds_context_t *ctx,
                        size_t rows, size_t columns, size_t width);
void *ds_request_resize(ds_status_t *status, ds_context_t *ctx, void *ptr,
                        size_t used, size_t count, size_t width);

#endif
