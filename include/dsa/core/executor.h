#ifndef DS_EXECUTOR_H
#define DS_EXECUTOR_H

/*
 * Executors: how a parallel step runs. The library stays free of threads
 * (C89 has none); an algorithm that has parallel work describes each step
 * as `tasks` independent tasks and hands them to an executor, which may
 * run them on the caller's threads, a pool, OpenMP, or one after another.
 * Tasks of one step never write the same memory and only read what the
 * step before wrote, so every executor gives the same result.
 *
 * To return DS_OK, run must call task(0, arg) through task(tasks-1, arg)
 * exactly once each, in any order. If scheduling fails it may skip work
 * and must return a negative error. Even on error, join every started
 * task and make its writes visible before returning. Do not retain arg.
 * Scans and PRAM operations copy this descriptor once. Keep self alive
 * and synchronize shared callback state for the whole call.
 * `workers` says how many tasks a step should be cut into to keep the
 * executor busy (algorithms make a few per worker); 0 counts as 1.
 *
 * ds_executor_sequential() runs the tasks in order on the calling thread.
 */

#include <dsa/core/status.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ds_task_fn)(size_t index, void *arg);

typedef struct ds_executor {
  ds_status_t (*run)(void *self, size_t tasks, ds_task_fn task, void *arg);
  void *self;
  size_t workers;
} ds_executor_t;

const ds_executor_t *ds_executor_sequential(void);

/* The half-open range [*lo, *hi) in a near-equal partition. Require
 * distinct outputs and index < tasks. Errors preserve both outputs. */
ds_status_t ds_executor_chunk(size_t n, size_t tasks, size_t index,
                               size_t *lo, size_t *hi);
/* how many tasks to cut n items into on ex (NULL: sequential), at least
 * 1, at most n (or 1 when n is 0) */
size_t ds_executor_tasks(const ds_executor_t *ex, size_t n);
/* NULL executor or NULL run selects sequential execution. Zero tasks
 * succeeds without a callback. Positive run statuses are DS_ERR_CALLBACK. */
ds_status_t ds_executor_run(const ds_executor_t *ex, size_t tasks,
                             ds_task_fn task, void *arg);

#ifdef __cplusplus
}
#endif

#endif /* DS_EXECUTOR_H */
