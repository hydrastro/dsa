#include <stdlib.h>
/*
 * Adaptive radix tree (ART) as a string-keyed map to integer values.
 *
 * ART is a value-mapping container: insert associates a key with a void*
 * value, get returns that value or NULL when the key is absent, and walk
 * visits keys in lexicographic order. Internally the nodes grow and shrink
 * between four layouts (4/16/48/256 children) so memory tracks the actual
 * fan-out.
 */
#include <dsa.h>
#include <stdio.h>
#include <string.h>

static int walk_index;

static void print_entry(const unsigned char *key, size_t len, void *value,
                        void *user) {
  (void)user;
  printf("  %2d. %.*s = %ld\n", walk_index++, (int)len, (const char *)key,
         *(const long *)value);
}

static long get(ds_art_t *art, const char *key) {
  void *value = ds_art_get(art, (const unsigned char *)key, strlen(key));
  return value == NULL ? 0 : *(const long *)value;
}

int main(void) {
  ds_art_t *art = ds_art_create(NULL);

  static const char *const keys[] = {
      "romane", "romanus", "romulus", "rubens", "ruber", "rubicon", "rubicundus"};
  long values[sizeof(keys) / sizeof(keys[0])];
  size_t i;
  if (art == NULL) {
    return EXIT_FAILURE;
  }
  for (i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
    values[i] = (long)i + 1;
    if (ds_art_insert(art, (const unsigned char *)keys[i], strlen(keys[i]),
                      &values[i]) != DS_OK) {
      ds_art_destroy(art, NULL);
      return EXIT_FAILURE;
    }
  }

  printf("size: %lu\n", (unsigned long)ds_art_size(art));

  /* point lookups */
  printf("romulus -> %ld\n", get(art, "romulus"));
  printf("rubicon -> %ld\n", get(art, "rubicon"));
  printf("missing -> %s\n",
         ds_art_get(art, (const unsigned char *)"missing", 7) == NULL
             ? "(absent)"
             : "(present)");

  /* lexicographic iteration */
  printf("all keys in order:\n");
  walk_index = 1;
  ds_art_walk(art, print_entry, NULL);

  ds_art_destroy(art, NULL);
  return EXIT_SUCCESS;
}
