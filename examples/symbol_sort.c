#include <dsa/algorithms/sort_dist.h>
#include <stdio.h>
#include <stdlib.h>

/* A label can contain zero. Its length determines where it ends. */
typedef struct label {
  unsigned long symbols[3];
  size_t length;
  const char *name;
} label_t;

static ds_status_t symbol_at(const void *item, size_t depth,
                              unsigned long *out, void *user) {
  const label_t *label = (const label_t *)item;
  (void)user;
  if (depth >= label->length) {
    return DS_NOT_FOUND;
  }
  *out = label->symbols[depth];
  return DS_OK;
}

int main(void) {
  label_t labels[] = {
      {{256, 0, 0}, 2, "first copy"},
      {{65535, 0, 0}, 1, "largest symbol"},
      {{256, 0, 0}, 1, "shorter prefix"},
      {{0, 0, 0}, 1, "zero"},
      {{256, 0, 0}, 2, "second copy"}};
  label_t scratch[sizeof(labels) / sizeof(labels[0])];
  size_t count = sizeof(labels) / sizeof(labels[0]);
  size_t i;
  size_t j;
  ds_status_t st;

  /* A scratch array keeps the two copies in input order. */
  st = ds_symbol_radix_sort(labels, count, sizeof(label_t), symbol_at, NULL,
                            16, scratch, NULL);
  if (st != DS_OK) {
    fprintf(stderr, "Sort failed (%d)\n", (int)st);
    return EXIT_FAILURE;
  }
  for (i = 0; i < count; i++) {
    printf("%-15s", labels[i].name);
    for (j = 0; j < labels[i].length; j++) {
      printf(" %lu", labels[i].symbols[j]);
    }
    putchar('\n');
  }
  return EXIT_SUCCESS;
}
