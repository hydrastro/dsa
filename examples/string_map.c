#include <stdlib.h>
#include <dsa.h>
#include <stdio.h>

int main(void) {
  ds_string_map_t *map;
  void *value;
  ds_status_t st;

  st = ds_string_map_create_context(NULL, &map);
  if (st == DS_OK) {
    st = ds_string_map_put(map, "hello", "world");
  }
  if (st == DS_OK) {
    st = ds_string_map_get(map, "hello", &value);
  }
  if (st == DS_OK) {
    printf("%s\n", (char *)value);
  }
  ds_string_map_destroy(map);
  return st == DS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
