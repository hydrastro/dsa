/*
 * AVL tree as an ordered set of integers.
 *
 * Like all the intrusive trees here, you supply a comparison function over the
 * embedded nodes and recover your record with DS_CAST(). An in-order walk visits
 * keys in sorted order.
 */
#include <dsa.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct entry {
  ds_avl_node_t node;
  int key;
} entry_t;

static int compare_entries(ds_avl_node_t *a, ds_avl_node_t *b) {
  int x = DS_CAST(a, entry_t)->key;
  int y = DS_CAST(b, entry_t)->key;
  return (x > y) - (x < y);
}

static void print_key(ds_avl_node_t *node) {
  printf("%d ", DS_CAST(node, entry_t)->key);
}

int main(void) {
  ds_avl_t *tree = ds_avl_create(NULL);
  int keys[7];
  int i;
  entry_t records[7];
  entry_t probe;

  if (tree == NULL) {
    return EXIT_FAILURE;
  }
  keys[0] = 50;
  keys[1] = 30;
  keys[2] = 70;
  keys[3] = 20;
  keys[4] = 40;
  keys[5] = 60;
  keys[6] = 80;

  for (i = 0; i < 7; ++i) {
    records[i].key = keys[i];
    if (ds_avl_insert(tree, &records[i].node, compare_entries) != DS_OK) {
      ds_avl_destroy_tree(tree, NULL);
      return EXIT_FAILURE;
    }
  }

  printf("in-order (sorted): ");
  ds_avl_inorder_walk_tree(tree, print_key);
  printf("\n");

  /* membership query: search returns the node, or the tree's nil sentinel */
  probe.key = 40;
  if (ds_avl_search(tree, &probe.node, compare_entries) != tree->nil) {
    printf("40 is present\n");
  }
  probe.key = 41;
  if (ds_avl_search(tree, &probe.node, compare_entries) == tree->nil) {
    printf("41 is absent\n");
  }

  ds_avl_destroy_tree(tree, NULL);
  return EXIT_SUCCESS;
}
