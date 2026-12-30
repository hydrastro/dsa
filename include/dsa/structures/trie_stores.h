#ifndef DS_TRIE_STORES_H
#define DS_TRIE_STORES_H

/*
 * Additional child stores for the trie (trie.h), built only on the public
 * ds_trie_store_ops_t contract. Pick one with ds_trie_config_t.store_ops:
 *
 *   ds_trie_rh_map_store_ops()      children in a Robin Hood hash map
 *                                   (rh_map.h): O(1) child lookup, compact
 *                                   open addressing, no per-child nodes.
 *   ds_trie_sorted_vec_store_ops()  children in a sorted vector (vec.h) with
 *                                   binary search: the smallest memory per
 *                                   child, and walks visit children in
 *                                   slice order, so traversals are sorted.
 *
 * Both provide next (trie.h), so tries on them walk, copy and destroy
 * themselves without recursion. The Robin Hood store's
 * order is the map's stable order (ds_rh_map_after: by hash, kept through
 * growth); the vector finds a child by address, at the place it answered
 * last, so walking it costs O(1) a step.
 *
 * Memory: the store and its nested map or vector use the trie's context.
 * That context and its user state must outlive the trie and all its copies.
 *
 * A custom store supplies the same seven operations. The trie handles
 * traversal and rollback. See ds_trie_store_ops_t for callback contracts.
 */

#include <dsa/structures/trie.h>

#ifdef __cplusplus
extern "C" {
#endif

const ds_trie_store_ops_t *ds_trie_rh_map_store_ops(void);
const ds_trie_store_ops_t *ds_trie_sorted_vec_store_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* DS_TRIE_STORES_H */
