/* A cooperative scheduler runs two imports on the same thread. Each import
 * has a separate diagnostic collector. The display has room for one message per frame. */
#include <dsa/core/context.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct import_job {
  ds_reporter_t reporter;
  ds_diagnostics_t messages;
  size_t next;
} import_job_t;

static ds_reporter_t *current_reporter(void *user) {
  import_job_t *job = *(import_job_t **)user;
  return job == NULL ? NULL : &job->reporter;
}

static ds_status_t show(ds_diagnostic_sink_t *sink,
                        const ds_diagnostic_t *record) {
  size_t *space = (size_t *)sink->user;
  if (*space == 0) {
    return DS_ERR_RANGE;
  }
  if (puts(record->message) == EOF) {
    return DS_ERR_IO;
  }
  --*space;
  return DS_OK;
}

int main(void) {
  static const ds_diagnostic_desc_t skipped = {
      "import/skipped", DS_DIAG_WARNING, "import", "Skipped an empty row"};
  static const ds_diagnostic_desc_t done = {
      "import/done", DS_DIAG_INFO, "import", "Import complete"};
  import_job_t jobs[2];
  import_job_t *active = NULL;
  ds_context_t context;
  ds_status_t st;
  size_t i, space;
  ds_diagnostic_sink_t display;

  ds_context_init(&context);
  ds_context_set_reporter_provider(&context, current_reporter, &active);
  for (i = 0; i < 2; ++i) {
    ds_diagnostics_init(&jobs[i].messages);
    ds_reporter_init(&jobs[i].reporter, ds_diagnostics_sink(&jobs[i].messages));
    jobs[i].next = 0;
  }
  active = &jobs[0];
  st = DS_CONTEXT_DIAG(&context, &skipped, NULL, 0);
  for (i = 0; st == DS_OK && i < 2; ++i) {
    active = &jobs[i];
    st = DS_CONTEXT_DIAG(&context, &done, NULL, 0);
  }
  active = NULL;

  display.emit = show;
  display.user = &space;
  for (i = 0; st == DS_OK && i < 2; ++i) {
    printf("Import %lu\n", (unsigned long)i + 1);
    do {
      space = 1;
      st = ds_diagnostics_emit_from(&jobs[i].messages, &display, &jobs[i].next);
      /* A full frame rejected the next record before displaying it. */
    } while (st == DS_ERR_RANGE && space == 0);
  }
  for (i = 0; i < 2; ++i) {
    ds_diagnostics_destroy(&jobs[i].messages);
  }
  if (st != DS_OK) {
    fprintf(stderr, "%s\n", ds_status_name(st));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
