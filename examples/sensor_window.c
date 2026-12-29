/* A sensor keeps the four most recent measurements. The ring and the
 * running statistics both fit in caller-owned storage. */
#include <dsa_embedded.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  const int readings[] = {18, 19, 21, 20, 22, 21};
  int slots[4];
  int sample;
  size_t i;
  ds_array_deque_t window;
  ds_welford_t stats;
  ds_status_t status;

  status = ds_array_deque_init_buffer(&window, sizeof slots[0], slots,
                                      sizeof slots / sizeof slots[0]);
  if (status != DS_OK) {
    return EXIT_FAILURE;
  }
  for (i = 0; i < sizeof readings / sizeof readings[0]; i++) {
    status = ds_array_deque_push_back_overwrite(&window, &readings[i], NULL,
                                                NULL);
    if (status != DS_OK) {
      break;
    }
  }

  ds_welford_init(&stats);
  for (i = 0; status == DS_OK && i < ds_array_deque_size(&window); i++) {
    status = ds_array_deque_get(&window, i, &sample);
    if (status == DS_OK) {
      status = ds_welford_add_ex(&stats, (double)sample);
    }
  }
  ds_array_deque_destroy(&window);
  if (status != DS_OK) {
    fprintf(stderr, "Sensor window failed (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }
  printf("Last %lu readings averaged %.1f degrees.\n",
         (unsigned long)stats.count, ds_welford_mean(&stats));
  return EXIT_SUCCESS;
}
