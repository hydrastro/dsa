#ifndef DS_INTERNAL_CALLBACK_H
#define DS_INTERNAL_CALLBACK_H

#include <dsa/core/status.h>

/* Call after consuming the outcomes documented for this operation. */
static ds_status_t ds_callback_status(ds_status_t st) {
  return st > DS_OK ? DS_ERR_CALLBACK : st;
}

#endif
