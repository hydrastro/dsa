#include <stdlib.h>
/*
 * Melding priority queues: when nodes move and when items are copied.
 *
 * A native meld moves the absorbed queue's nodes, so its handles stay
 * valid and now address items in the receiving queue. That requires the
 * same order (compare function and user data) and memory either context
 * can release (ds_context_compatible). The atomic copying path reads
 * the source without changing it and keeps handles for rollback. Only
 * after all copies succeed do the source handles become invalid.
 */
#include <dsa_embedded.h>
#include <stdio.h>

static unsigned char storage[8192];

static int ascending(const void *a, const void *b, void *user) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  (void)user;
  return (x > y) - (x < y);
}

static int descending(const void *a, const void *b, void *user) {
  return ascending(b, a, user);
}

static ds_status_t jobs(bool keep_handles) {
  ds_context_t context;
  ds_arena_t arena;
  ds_pq_t p = {0}, q = {0};
  ds_pq_handle_t h = NULL;
  ds_status_t st;
  size_t moved = 0;
  int i, x;

  ds_context_init(&context);
  st = ds_arena_init(&arena, storage, sizeof storage);
  if (st != DS_OK) {
    return st;
  }
  st = ds_context_use_arena(&context, &arena);
  if (st != DS_OK) {
    return st;
  }
  st = ds_pq_init(&p, ds_pq_pairing_ops(), sizeof(int), ascending, NULL,
                  &context);
  if (st != DS_OK) {
    goto done;
  }
  st = ds_pq_init(&q, keep_handles ? ds_pq_pairing_ops() : ds_pq_binary_ops(),
                  sizeof(int), keep_handles ? ascending : descending, NULL,
                  &context);
  if (st != DS_OK) {
    goto done;
  }
  for (i = 0; i < 5; i++) {
    x = 10 + i;
    st = ds_pq_push(&p, &x, NULL);
    if (st != DS_OK) {
      goto done;
    }
    x = 20 + i;
    st = ds_pq_push(&q, &x, keep_handles && i == 4 ? &h : NULL);
    if (st != DS_OK) {
      goto done;
    }
  }

  /* Require a native meld if we will use a source handle again. */
  st = ds_pq_meld_ex(&p, &q, keep_handles ? DS_PQ_MELD_NATIVE
                                          : DS_PQ_MELD_ATOMIC, &moved);
  if (st != DS_OK) {
    fprintf(stderr, "Transferred %lu jobs before failure\n",
            (unsigned long)moved);
    goto done;
  }
  if (keep_handles) {
    x = 1;
    st = ds_pq_update(&p, h, &x);
    if (st != DS_OK) {
      goto done;
    }
  }

  printf("%s (%lu jobs transferred)", keep_handles ? "Native" : "Copy",
         (unsigned long)moved);
  while ((st = ds_pq_pop(&p, &x)) == DS_OK) {
    printf(" %d", x);
  }
  putchar('\n');
  if (st == DS_EMPTY) {
    st = DS_OK;
  }
done:
  ds_pq_destroy(&q);
  ds_pq_destroy(&p);
  ds_arena_destroy(&arena);
  return st;
}

int main(void) {
  ds_status_t st = jobs(true);
  if (st == DS_OK) {
    st = jobs(false);
  }
  if (st != DS_OK) {
    fprintf(stderr, "Job queue failed (%s)\n", ds_status_name(st));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
