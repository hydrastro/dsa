/* Counts are meaningful only together with the search status. */
#include <dsa.h>
#include <stdio.h>
#include <stdlib.h>

static bool first_match(size_t position, void *user) {
  (void)user;
  printf("First match at %lu\n", (unsigned long)position);
  return false;
}

static void *no_memory(size_t size, void *user) {
  (void)size;
  (void)user;
  return NULL;
}

int main(void) {
  const unsigned char text[] = "banana";
  const unsigned char pattern[] = "ana";
  ds_context_t context;
  ds_status_t status;
  size_t count;
  status = ds_string_search(DS_SEARCH_BRUTE_FORCE, text, 6, pattern, 3,
                            NULL, NULL, &count, NULL);
  printf("Complete search: %s, count=%lu\n", ds_status_name(status),
         (unsigned long)count);
  if (status != DS_OK) {
    return EXIT_FAILURE;
  }
  status = ds_string_search(DS_SEARCH_BRUTE_FORCE, text, 6, pattern, 3,
                            first_match, NULL, &count, NULL);
  printf("Callback stop: %s, count=%lu\n", ds_status_name(status),
         (unsigned long)count);
  if (status != DS_STOP) {
    return EXIT_FAILURE;
  }
  ds_context_init(&context);
  context.alloc = no_memory;
  status = ds_string_search(DS_SEARCH_MORRIS_PRATT, text, 6, pattern, 3,
                            NULL, NULL, &count, &context);
  printf("No scratch memory: %s, count=%lu\n", ds_status_name(status),
         (unsigned long)count);
  return status == DS_ERR_ALLOC ? EXIT_SUCCESS : EXIT_FAILURE;
}
