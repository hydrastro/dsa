#include "core/callback.h"
#include <dsa/core/executor.h>

static ds_status_t ex_sequential_run(void *self, size_t tasks, ds_task_fn task,
                                     void *arg) {
  size_t i;
  (void)self;
  for (i = 0; i < tasks; i++) {
    task(i, arg);
  }
  return DS_OK;
}

static const ds_executor_t ex_sequential = {ex_sequential_run, NULL, 1};

const ds_executor_t *ds_executor_sequential(void) { return &ex_sequential; }

ds_status_t ds_executor_chunk(size_t n, size_t tasks, size_t index,
                               size_t *lo, size_t *hi) {
  size_t q;
  size_t r;
  if (lo == NULL || hi == NULL) {
    return DS_ERR_NULL;
  }
  if (lo == hi) {
    return DS_ERR_INVALID;
  }
  if (index >= tasks) {
    return DS_ERR_RANGE;
  }
  q = n / tasks;
  r = n % tasks;
  *lo = q * index + (index < r ? index : r);
  *hi = *lo + q + (index < r ? 1 : 0);
  return DS_OK;
}

size_t ds_executor_tasks(const ds_executor_t *ex, size_t n) {
  size_t w = ex != NULL && ex->run != NULL ? ex->workers : 1;
  size_t t = w > 1 ? (w > (size_t)-1 / 4 ? (size_t)-1 : 4 * w) : 1;
  if (t > n) {
    t = n;
  }
  return t > 0 ? t : 1;
}

ds_status_t ds_executor_run(const ds_executor_t *ex, size_t tasks,
                             ds_task_fn task, void *arg) {
  if (tasks == 0) {
    return DS_OK;
  }
  if (task == NULL) {
    return DS_ERR_NULL;
  }
  if (ex == NULL || ex->run == NULL) {
    return ex_sequential_run(NULL, tasks, task, arg);
  }
  return ds_callback_status(ex->run(ex->self, tasks, task, arg));
}
