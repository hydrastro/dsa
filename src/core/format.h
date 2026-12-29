#ifndef DS_INTERNAL_FORMAT_H
#define DS_INTERNAL_FORMAT_H

#include <limits.h>
#include <stddef.h>

/* The plain diagnostic formats need only literal text, strings and one
 * unsigned line number. Keep both the write bound and the length that
 * would have been written, without variadic formatting or allocation. */
typedef struct ds_text_buffer {
  char *next;
  size_t remaining;
  int length;
} ds_text_buffer_t;

static void ds_text_begin(ds_text_buffer_t *b, char *out, size_t capacity) {
  b->next = out;
  b->remaining = capacity - 1;
  b->length = 0;
}

static void ds_text_append(ds_text_buffer_t *b, const char *s) {
  while (*s != '\0') {
    if (b->remaining != 0) {
      *b->next++ = *s;
      b->remaining--;
    }
    if (b->length >= 0) {
      b->length = b->length == INT_MAX ? -1 : b->length + 1;
    }
    s++;
  }
}

static void ds_text_record(ds_text_buffer_t *b, const char *level,
                           const char *id, const char *module,
                           const char *message) {
  ds_text_append(b, "[");
  ds_text_append(b, level);
  ds_text_append(b, "] ");
  ds_text_append(b, id);
  ds_text_append(b, " (");
  ds_text_append(b, module);
  ds_text_append(b, "): ");
  ds_text_append(b, message);
}

static int ds_text_end(ds_text_buffer_t *b) {
  *b->next = '\0';
  return b->length;
}

#endif /* DS_INTERNAL_FORMAT_H */
