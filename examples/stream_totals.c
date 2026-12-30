/* Each sensor reports in tenths of a degree. Negative readings here are
 * valid. The device reserves -999 for a missing reading. */
#include <dsa/algorithms/scan.h>
#include <stdio.h>
#include <stdlib.h>

static ds_status_t recorded(const ds_iter_item_t *item, bool *keep, void *u) {
  (void)u;
  *keep = *(const int *)item->value != -999;
  return DS_OK;
}

static ds_status_t widen(const ds_iter_item_t *item, ds_iter_item_t *out,
                         void *scratch) {
  long *sample = scratch;
  *sample = *(const int *)item->value;
  out->value = sample;
  out->value_size = sizeof(*sample);
  return DS_OK;
}

static void add(void *out, const void *left, const void *right, void *u) {
  (void)u;
  *(long *)out = *(const long *)left + *(const long *)right;
}

int main(void) {
  static const int samples[] = {18, -999, -7, 3, 10};
  static const long zero = 0;
  static const ds_monoid_t sum = {sizeof(long), &zero, add, NULL, NULL, NULL};
  ds_iter_t source = {0}, valid = {0}, values = {0};
  ds_status_t st;
  long sample, total;

  st = ds_iter_array(&source, samples, sizeof(samples) / sizeof(samples[0]),
                     sizeof(samples[0]));
  if (st == DS_OK) {
    st = ds_iter_filter(&valid, &source, recorded, NULL);
  }
  if (st == DS_OK) {
    st = ds_iter_map(&values, &valid, widen, &sample);
  }
  if (st == DS_OK) {
    st = ds_reduce_iter(&sum, &values, &total);
  }
  if (st == DS_OK && values.position > 0) {
    printf("Mean temperature %.1f C\n",
           (double)total / (10.0 * (double)values.position));
  }
  (void)ds_iter_destroy(&values);
  (void)ds_iter_destroy(&valid);
  (void)ds_iter_destroy(&source);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
