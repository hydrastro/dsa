#include <stdlib.h>
#include <dsa.h>
#include <stdio.h>

int main(void) {
  ds_context_t context;
  ds_arena_t arena;
  unsigned char buffer[256];
  char *message;
  void *memory;
  ds_status_t st;

  ds_context_init(&context);
  if (ds_arena_init(&arena, buffer, sizeof(buffer)) != DS_OK) {
    return EXIT_FAILURE;
  }
  if (ds_context_use_arena(&context, &arena) != DS_OK) {
    return EXIT_FAILURE;
  }

  st = ds_context_try_alloc(&context, 16, sizeof(*message), &memory);
  if (st != DS_OK) {
    fprintf(stderr, "Cannot reserve message storage (%s)\n", ds_status_name(st));
    ds_arena_destroy(&arena);
    return EXIT_FAILURE;
  }
  message = (char *)memory;
  message[0] = 'd';
  message[1] = 's';
  message[2] = '\0';
  printf("%s arena-used=%lu\n", message, (unsigned long)ds_arena_used(&arena));
  ds_arena_destroy(&arena);
  return EXIT_SUCCESS;
}
