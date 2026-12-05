/* An ordinary container failure becomes an owned application Result. */
#include <dsa.h>
#include <stdio.h>
#include <stdlib.h>

static void *no_memory(size_t size, void *user) {
  (void)size;
  (void)user;
  return NULL;
}

/* The returned status describes construction; out holds the domain outcome. */
static ds_status_t run(ds_result_t *out) {
  ds_context_t context;
  ds_vec_t values;
  ds_error_snapshot_t *error = NULL;
  ds_error_t view;
  ds_status_t status;
  int value = 42;

  ds_context_init(&context);
  context.alloc = no_memory;
  status = ds_vec_init(&values, sizeof(value), &context);
  if (status != DS_OK) {
    return status;
  }
  status = ds_vec_append(&values, &value, 1);
  if (status != DS_OK) {
    /* This allocation path records a static borrowed error. Copy the view
     * before cleanup; snapshot it with a context that can still allocate. */
    view = *ds_context_last_error(&context);
    ds_vec_destroy(&values);
    status = ds_error_snapshot_create(&view, NULL, NULL, &error);
    if (status != DS_OK) {
      return status;
    }
    status = ds_result_err_snapshot(out, error, NULL, NULL);
    ds_error_snapshot_release(error);
    return status;
  }
  ds_vec_destroy(&values);
  return ds_result_ok_ptr(out, NULL, NULL, NULL);
}

int main(void) {
  ds_result_t result;
  const ds_error_snapshot_t *error;
  ds_status_t status;
  ds_context_t context;
  void *memory;
  ds_context_init(&context);
  memory = ds_context_calloc(&context, (size_t)-1, 2);
  if (memory != NULL) {
    ds_context_free(&context, memory);
    return EXIT_FAILURE;
  }
  printf("Overflow rejected: %s\n",
         ds_status_name(ds_context_last_error(&context)->status));
  ds_context_clear_error(&context);
  context.flags = DS_CONTEXT_NO_LAST_ERROR;
  status = ds_context_set_error_desc(&context, NULL, NULL, 0, NULL);
  if (status != DS_ERR_INTERNAL ||
      ds_context_last_error(&context)->status != DS_OK) {
    return EXIT_FAILURE;
  }
  ds_result_init(&result);
  status = run(&result);
  if (status != DS_OK) {
    fprintf(stderr, "Could not construct the Result: %s\n",
            ds_status_name(status));
    ds_result_destroy(&result);
    return EXIT_FAILURE;
  }
  if (ds_result_is_err(&result)) {
    status = ds_result_error_snapshot(&result, &error);
    if (status != DS_OK) {
      ds_result_destroy(&result);
      return EXIT_FAILURE;
    }
    printf("Handled domain error: %s (%s)\n",
           ds_error_snapshot_get(error)->id,
           ds_status_name(ds_error_snapshot_get(error)->status));
  } else {
    puts("Operation succeeded");
  }
  ds_result_destroy(&result);
  return EXIT_SUCCESS;
}
