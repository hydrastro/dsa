/* Five samples need a chirp of length five and two vectors of length 16.
 * Reuse the same workspace for the forward and inverse transforms. */
#include <dsa/algorithms/fft.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  ds_complex_t samples[] = {{2, 0}, {3, 0}, {5, 0}, {7, 0}, {8, 0}};
  ds_complex_t work[37];
  size_t length = sizeof samples / sizeof samples[0];
  size_t capacity = sizeof work / sizeof work[0];
  size_t needed;
  ds_status_t status;

  status = ds_fft_workspace_size(length, &needed);
  if (status != DS_OK || needed > capacity) {
    return EXIT_FAILURE;
  }
  status = ds_fft_with_workspace(samples, length, false, work, capacity);
  if (status == DS_OK) {
    printf("Mean from the DC component is %.2f.\n",
           samples[0].re / (double)length);
    status = ds_fft_with_workspace(samples, length, true, work, capacity);
  }
  if (status != DS_OK) {
    fprintf(stderr, "Transform failed (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }
  printf("First restored sample is %.2f.\n", samples[0].re);
  return EXIT_SUCCESS;
}
