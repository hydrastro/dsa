#include <stdlib.h>
#include <dsa.h>
#include <stdio.h>

/* One finger tree, two views: the measure (count, max) makes it both an
 * indexed sequence (split by count) and a priority queue (look up the
 * first element reaching the maximum). */

typedef struct {
  long count;
  long max;
} measure_t;

static void measure(void *out, const void *elem, void *user) {
  measure_t *m = (measure_t *)out;
  (void)user;
  m->count = 1;
  m->max = *(const long *)elem;
}

static void combine(void *out, const void *a, const void *b, void *user) {
  const measure_t *x = (const measure_t *)a;
  const measure_t *y = (const measure_t *)b;
  measure_t *m = (measure_t *)out;
  (void)user;
  m->count = x->count + y->count;
  m->max = x->max > y->max ? x->max : y->max;
}

static bool count_above(const void *m, void *user) {
  return ((const measure_t *)m)->count > *(const long *)user;
}

static bool reaches(const void *m, void *user) {
  return ((const measure_t *)m)->max >= *(const long *)user;
}

static bool print(const void *elem, void *user) {
  (void)user;
  printf(" %ld", *(const long *)elem);
  return true;
}

int main(void) {
  static const measure_t identity = {0, -1};
  ds_ftree_config_t config = {0};
  ds_ftree_t seq = {0}, left = {0}, right = {0};
  ds_status_t st;
  const void *match;
  measure_t total;
  long i, k = 3;

  config.elem_size = sizeof(long);
  config.measure_size = sizeof(measure_t);
  config.measure = measure;
  config.combine = combine;
  config.identity = &identity;

  st = ds_ftree_init(&seq, &config);
  for (i = 0; st == DS_OK && i < 8; i++) {
    long v = (i * 5) % 8;
    st = ds_ftree_push_back(&seq, &v, &seq);
  }
  if (st != DS_OK) {
    goto done;
  }
  printf("sequence:");
  ds_ftree_visit(&seq, print, NULL);

  /* indexed access and splitting by position */
  st = ds_ftree_lookup_status(&seq, count_above, &k, &match);
  if (st != DS_OK) {
    goto done;
  }
  printf("\nelement 3: %ld\n", *(const long *)match);
  st = ds_ftree_split(&seq, count_above, &k, &left, &right);
  if (st != DS_OK) {
    goto done;
  }
  printf("first 3:");
  ds_ftree_visit(&left, print, NULL);
  printf("\nrest:");
  ds_ftree_visit(&right, print, NULL);

  /* the maximum, found through the same measure */
  ds_ftree_measure(&seq, &total);
  st = ds_ftree_lookup_status(&seq, reaches, &total.max, &match);
  if (st == DS_OK) {
    printf("\nmax %ld (first such element %ld)\n", total.max,
           *(const long *)match);
  }

done:
  if (st != DS_OK) {
    fprintf(stderr, "Sequence operation failed (%s)\n", ds_status_name(st));
  }
  ds_ftree_release(&left);
  ds_ftree_release(&right);
  ds_ftree_release(&seq);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
