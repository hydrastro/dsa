#ifndef DSA_EMBEDDED_H
#define DSA_EMBEDDED_H

/* Public modules in libdsa-embedded.a. Bind an allocator to a context
 * before using a dynamically allocated container. */
#include <dsa/core/allocators.h>
#include <dsa/core/buddy_allocator.h>
#include <dsa/core/checked.h>
#include <dsa/core/common.h>
#include <dsa/core/context.h>
#include <dsa/core/diagnostic.h>
#include <dsa/core/diagnostic_log.h>
#include <dsa/core/error.h>
#include <dsa/core/iter.h>
#include <dsa/core/platform.h>
#include <dsa/core/result.h>
#include <dsa/core/schema.h>
#include <dsa/core/stage.h>
#include <dsa/core/status.h>
#include <dsa/core/version.h>

#include <dsa/algorithms/bits.h>
#include <dsa/algorithms/combinatorics.h>
#include <dsa/algorithms/elem.h>
#include <dsa/algorithms/hash.h>
#include <dsa/algorithms/numeric.h>
#include <dsa/algorithms/sequence.h>

#include <dsa/structures/ab_tree.h>
#include <dsa/structures/aho_corasick.h>
#include <dsa/structures/array_deque.h>
#include <dsa/structures/bitset.h>
#include <dsa/structures/bitvector.h>
#include <dsa/structures/bp_tree.h>
#include <dsa/structures/circular_buffer.h>
#include <dsa/structures/coalesced_map.h>
#include <dsa/structures/cuckoo_map.h>
#include <dsa/structures/deque.h>
#include <dsa/structures/dfuds.h>
#include <dsa/structures/dlist.h>
#include <dsa/structures/elias_fano.h>
#include <dsa/structures/extendible_hash.h>
#include <dsa/structures/fenwick_tree.h>
#include <dsa/structures/fusion_tree.h>
#include <dsa/structures/iblt.h>
#include <dsa/structures/linear_hash_map.h>
#include <dsa/structures/list.h>
#include <dsa/structures/louds.h>
#include <dsa/structures/map_iface.h>
#include <dsa/structures/open_map.h>
#include <dsa/structures/ordered_iface.h>
#include <dsa/structures/packed_array.h>
#include <dsa/structures/queue.h>
#include <dsa/structures/rank_select.h>
#include <dsa/structures/rh_map.h>
#include <dsa/structures/ring_list.h>
#include <dsa/structures/rrb_vector.h>
#include <dsa/structures/segment_tree.h>
#include <dsa/structures/stack.h>
#include <dsa/structures/swiss_map.h>
#include <dsa/structures/vec.h>
#include <dsa/structures/wavelet_matrix.h>
#include <dsa/structures/wavelet_tree.h>
#include <dsa/structures/xfast_trie.h>
#include <dsa/structures/yfast_trie.h>

#endif /* DSA_EMBEDDED_H */
