# Contracts between components

The capability interfaces (maps, ordered maps, priority queues, rank/select,
approximate membership, replacement policies, page stores, the inverted
index's dictionaries, codecs and scorers, and the suffix array builders that
`dsa/structures/fm_index.h`, `dsa/structures/suffix_array.h` and `dsa/structures/r_index.h` share) let one structure
be built from another chosen by the caller. An operation table alone does not
make two components compatible, though: they also have to agree on element
layout and ownership, on order, on memory, on what a failure leaves behind,
on how long cursors and handles live, and on what each operation costs. This
document collects those agreements and points to where each is implemented.

## Native bytes and octets

Lengths for memory, allocations and element strides count C bytes, the
units of `sizeof`. Each holds `CHAR_BIT` bits. An octet always holds eight.
`<dsa/core/platform.h>` exposes `DS_NATIVE_OCTETS` for this distinction and
`DS_ULONG_IS_32` and `DS_ULONG_IS_64` for the value width of unsigned long.
For a shift or a packed word, use `DS_ULONG_BITS` or `DS_SIZE_BITS`.
These exclude padding. They may call a function on uncommon targets.
For a fixed array bound, `DS_STORAGE_BITS(type)` is a constant upper
bound that includes padding.

Initialize pointer-bearing records with their initializer function or a C
initializer such as `ds_diagnostic_t event = {0};`. The latter initializes
pointers to NULL and floating-point fields to zero using their own types.
A bytewise fill has a different contract. In particular,
`ds_context_calloc` clears the bytes and has no information about the
types stored there.

For a native bitmap, `DS_BYTES_FOR_BITS(n)` rounds up without adding
to `n` first. Use a side-effect-free expression as its argument.
Inversion lists and weak heaps store bit zero in the low bit of the
first `unsigned char` and use all `CHAR_BIT` bits of each element.
Posting codecs in the inverted index use eight bits per element.
Its in-memory deletion marks use the native bitmap layout.

X-fast, Y-fast and van Emde Boas trees accept universe widths through
`DS_ULONG_BITS`. The fusion tree fits eight fields into a word with at
least 64 value bits and five into smaller words. Numeric keys and
automaton states compare by value. For spatial indexes, a coordinate
of `-0.0` matches `+0.0`. Distinct finite coordinates remain distinct
regardless of how small the difference is.

The three rank/select backends, wavelet matrix, LOUDS, balanced
parentheses and DFUDS share the same packing. Bit zero is the low
bit of the first unsigned long. Consecutive words each carry
`DS_ULONG_BITS` bits. Ignore unused high bits in the final word.
An eight-bit lookup in the parentheses index can cross a word boundary.

When building LOUDS, balanced parentheses or DFUDS from a parent array,
siblings retain their input order. The optional numbering array is written
only on success, including when a custom rank/select backend is used.

The Swiss map uses one C byte per control code. Its word probes pack
four or eight logical lanes. A direct load requires a known byte order
and a padding-free word of matching size. Other targets pack the lanes
explicitly. Define `DS_SWISS_MAP_PORTABLE` when compiling the library to
select explicit packing without changing the table layout.

### Choosing a hash or checksum

A buffer of three C bytes holds 48 bits on a machine with 16-bit bytes.
If those elements are three octets from a packet, the checksum needs
to cover 24 bits. Pick the function according to what the buffer represents.

- `ds_crc32` and `ds_crc32c` consume every bit of a native byte, low bit
  first. Start with zero and pass each result to the next call.
- `ds_crc32_octets` and `ds_crc32c_octets` consume exactly eight bits
  per element. A value above 255 returns `DS_ERR_RANGE` and leaves the
  output untouched. Keep the same unit throughout a stream.
- FNV-1a, Murmur3, xxHash32, Adler-32 and Fletcher-16 also have checked
  `_octets` functions. Their native versions split each element into
  `ceil(CHAR_BIT / 8)` octets, low octet first. Unused high bits of the
  last octet are zero. Adler-32 starts with 1. Fletcher-16 is one-shot.

On an eight-bit machine the native and octet functions give the same
answer without a separate range scan. For an independent check, use
`ds_octets_validate(data, count)`. A null input is valid when count is zero.

SHA-2 and HMAC take one octet per input element. Check the return value
of each update before finalizing a stream. An out-of-range element
returns `DS_ERR_RANGE` without changing the state. The same range check
applies to one-shot calls, digest-to-hex conversion, Ed25519 and X25519.
The generic digest callbacks require validated octets. HSA Delta works
on native bytes and feeds the reference digest the same low-to-high
octet groups as the native hash functions.

### Sorting variable-length keys

The [symbol sort example](../examples/symbol_sort.c) uses labels
containing 0, 256 and 65535. `ds_symbol_radix_sort` asks for one
`unsigned long` at a time. Return `DS_OK` for a symbol and
`DS_NOT_FOUND` for any position at or past the end. This places a
prefix before its extensions, even when the next symbol is zero.
Any other status stops the sort and propagates to the caller.

Use `CHAR_BIT` for a native byte, the declared width for a smaller
alphabet, or zero to allow every `unsigned long`. Digits run from high
to low in groups of up to eight bits. The bucket table stays the same
size for all widths. Provide a disjoint scratch array of `count`
elements to preserve ties. Pass `NULL` to permute in place.

MSD radix sort, American flag sort, multikey quicksort and blind sort
use the octet callback. It returns -1 at the end and 0 through 255
for data. The sorters inspect only the prefixes needed for ordering.
An invalid symbol in a prefix they read returns `DS_ERR_RANGE`.
On failure the input may have been permuted. A callback must return
the same answer each time it sees the same key and position.

### Text and binary keys

`ds_string_search`, Commentz-Walter, Aho-Corasick, Myers and Sellers
compare full native bytes. Match positions count native elements.
With a symbol above 255, the DFA, KmpSkip and Reverse Colussi choices
use Two Way. Aho-Corasick stores one child inline, searches sorted
branches by binary search and uses a direct table for large branches
on eight-bit machines. Compiling its failure links needs no scratch.

`ds_suffix_array` orders native bytes. For SA-IS, `ds_sa_build` accepts
octets and `ds_sa_build_int` takes integer symbols in a caller-defined
alphabet. ART, the FM-index, the r-index and the two BWT operations
in `suffix_tree.h` have octet alphabets. Their checked operations reject
a symbol above 255. Membership and count queries treat it as absent.

Huffman, adaptive Huffman, arithmetic coding, LZW, move-to-front and
BSTW operate on octets. Use `ds_move_to_front_encode` and
`ds_move_to_front_decode` to check the status. Bit streams run most
significant bit first. `ds_bit_reader_init` checks that the bit count
fits in `size_t` before updating the reader.

A string stores native bytes, including embedded zeros. `ds_str_find_ex`
and `ds_str_rfind_ex` report positions in `size_t`. UTF-8 decoding treats
each element as an octet and rejects values above 255 even when the
caller relaxes scalar validation.

### Storage

SSTable and LSM keys, values and metadata hold one octet per C byte.
Image offsets count those elements. A reader or page store on a wider
machine must unpack external octets accordingly. The same rule applies
to filter images. Saving and loading a filter requires matching 32-bit
or 64-bit `unsigned long` value widths.

In the paged B+ tree, metadata, keys and links use little-endian octets.
An entry count occupies four slots and the other integer fields use
eight. The format supports unsigned long widths through 64 value bits.
Values are opaque native bytes. For exchange between machines, supply
a value encoding and a page store that agree on the same slot layout.

History's numeric helpers read and write eight little-endian octets.
An integer that does not fit its destination fails without overwriting
the caller's result. The size helpers use the full range of `size_t`
up to the format limit, even if `unsigned long` is narrower.

The write-ahead log preserves the full contents of native pages. Its
metadata uses octets and identifies the payload width. A valid log
from another byte width returns `DS_ERR_UNSUPPORTED` on open.

## Numerical buffers and ranges

- `ds_ext_gcd` takes signed inputs and writes the unsigned magnitude through `out_gcd`.
  On a two's complement machine the gcd of `LONG_MIN` and zero is one
  greater than `LONG_MAX`. Both coefficients still fit in signed longs.
- `ds_tri_size_ex` counts packed entries. The matrix routines check the
  byte size of every required layout before touching the entries.
- `ds_fft_workspace_size` reports a count of `ds_complex_t` elements.
  A radix-2 transform uses no workspace. For other positive lengths it
  uses `n + 2*m` elements, where `m` is the smallest power of two at least
  `2*n - 1`. The [workspace example](../examples/fft_workspace.c) reuses
  one buffer in both directions. A short buffer returns `DS_ERR_RANGE`
  before either array changes.
- Root solvers reject nonfinite arguments and function values. An
  exhausted iteration budget returns `DS_NOT_FOUND` and leaves the
  supplied output unchanged.
- `ds_rng_next` supplies 32 random bits. Bounded and signed range draws
  may consume multiple outputs. Sampling code should rely on the
  documented range or distribution. The number of draws can vary.

## Element schema

`dsa/core/schema.h` describes the values a container stores: size, alignment, copy
and destroy callbacks, user data and a representation id.

- **Policy follows from the callbacks.**
  - *Plain*: no callbacks. Elements are copied as bytes and nothing is released.
  - *Copy only*: a copy callback and no destroy. Copies are made by the callback, and nothing is released per element.
  - *Owned*: copy and destroy. Every copy is a clone that is released exactly once.
  - Destroy without copy is rejected: a structure that shares or hands out elements could not give out an owned copy.
- **Transfer services.** `ds_schema_transfer` names the service for moving
  elements between two containers:
  - *move*: the schemas are equal, so nodes or bytes move as they are and ownership travels with them.
  - *copy*: layout and id agree but the callbacks differ, so each element is cloned with the destination's copy and released with the source's destroy. An owned source requires a destination copy callback.
  - *none*: either schema is invalid, the layouts differ, or copying would discard ownership without cloning. A conversion is the caller's job.

  Structural O(log n) joining and O(n) conversion are different services, and the API keeps them apart.
- **Containers copy the schema at initialization.**
  `ds_pvec_config_from_schema`, `ds_rrb_config_from_schema` and
  `ds_ftree_config_set_schema` take the element size, callbacks and user
  data from a schema. Keep each resulting configuration alive and
  unchanged for the lifetime of its versions.
- **Owned values elsewhere.** Two algorithm drivers take ownership
  callbacks of their own:
  - `dsa/algorithms/dynamization.h` moves items as bytes between levels and never
    duplicates them; `ops.release` releases each item exactly once, when a
    rebuild drops it after its removal or at destroy.
  - `dsa/algorithms/anneal.h` takes `clone`, `copy` and `release` for states that own
    memory: the candidate is cloned once and exchanged bytewise on
    acceptance, and the best state is assigned with `copy`.

## Order

- **Sorting and selection.** Use a consistent order, including for keys
  in scratch space. The double comparator places NaNs last and treats them
  as equal. Stable sorts preserve the order of ties. A multiway merge
  breaks ties by the original input number, even when the optimal merge
  plan combines nonadjacent runs. The input and output arrays must be
  disjoint. Counting sort reports an out-of-range key before writing any
  output. Its counters are working space.
- **Search.** Lower and upper bounds are insertion positions. Binary search
  reports a lower bound even on a miss. Interpolation search on longs
  returns the first matching index, or the array length on a miss.
- **SSTables and LSM trees.** Both take a `ds_sstable_comparator_t` (compare
  function, user data, id). The id is written into every table, and a table
  opened with a different order is rejected, so persisted data cannot be read
  in the wrong order. Filters hash keys, so with a custom order they need a
  `ds_sstable_key_hash_t` consistent with it (equal keys hash equally,
  stable across runs): tables built with one mark their filter keyed, and
  readers use it only once the same hash is attached; without one, custom
  orders get no filter.
- **Priority queues.** A queue records its compare function and user data. A
  native meld requires matching backends and order, plus compatible
  memory unless the backend tracks allocation owners. `ds_pq_meld_ex`
  accepts `DS_PQ_MELD_NATIVE` to require handle preservation or
  `DS_PQ_MELD_COPY` to reinsert items using the receiving queue's order.
  `ds_pq_meld` selects `DS_PQ_MELD_AUTO`, which copies when the queues
  cannot use native meld. The checked count reports completed transfers
  even if a later push or pop fails. Native callback failures propagate
  directly and must leave both queues unchanged. `DS_PQ_MELD_ATOMIC`
  stages a reversible copy when native transfer is unavailable. See
  [transfer policies and rollback requirements](choosing.md#transferring-jobs).
  A custom destination opts in with `DS_PQ_REVERSIBLE_PUSH`.
- **Ordered maps.** The ordered capability's `compatible` operation checks
  layout and memory before `split` and `join`.

## Resources

A `ds_context_t` describes its allocator through resource traits:

| Trait | Meaning |
|---|---|
| `DS_RESOURCE_REALLOC` | resizes any live block |
| `DS_RESOURCE_FREE` | individual blocks can be freed |
| `DS_RESOURCE_FALLIBLE` | allocation may return NULL |
| `DS_RESOURCE_BOUNDED` | total capacity is limited |
| `DS_RESOURCE_FIXED_BLOCK` | only one block size is served |

The built-in allocators set their own traits. Check the return value from
each `ds_context_use_*` adapter before passing the context to a constructor.
A failed binding leaves the previous allocator in place. To use a custom
allocator, supply both allocation and release callbacks, clear unused
callbacks and describe its traits with `ds_context_set_resource`.

`ds_context_check_allocator` checks the allocation and release pair without
allocating or recording an error. For requests that must report the cause
directly, use `ds_context_try_alloc`, `ds_context_try_calloc` and
`ds_context_try_resize`. They take element counts and a width in native
bytes. Keep the existing pointer and the output slot separate.

| Result | What happened |
|---|---|
| `DS_OK` | The output is ready. A zero-byte request sets it to NULL and a zero-byte resize releases the old block. |
| `DS_ERR_OVERFLOW` | An element count times the width did not fit in `size_t`. No allocator ran. |
| `DS_ERR_UNSUPPORTED` | The context lacks a required callback. |
| `DS_ERR_ALLOC` | The allocator refused a nonzero request. |

On failure with a valid output slot, the function clears the slot and the
original allocation remains live. The status is independent of the reporter.
An arena can supply a no-op release. Only an explicit reset or destruction
makes its storage reusable.

`DS_MAX_ALIGN` measures the offset of a suitably aligned union after one
character. An ABI can give a 12-byte `long double` 4-byte alignment.
Arenas and pools align the actual address inside the supplied span.
Choose a smaller power of two only when it suffices for every stored
object. A pool with no complete aligned block has zero capacity.

Direct buddy allocations are aligned relative to the start of the arena.
`ds_context_use_buddy` requires an aligned arena of at least `DS_MAX_ALIGN`
bytes, returns a status and leaves the context unchanged on failure.
A context request for fewer bytes reserves at least that alignment.
Growing a buddy allocation may use free blocks on either side. Use the
returned pointer after success, even when the arena has no other free run.

`ds_ptr_offset` checks membership in a half-open range using integer
addresses. It rejects the end address and pointers outside the buffer.
These checks require a flat address space with power-of-two alignments
and addresses expressed in C bytes. The default integer type is `size_t`
on same-width targets. When sizes differ the compiler's `__UINTPTR_TYPE__`
is used if available. Set `DS_ADDRESS_TYPE` to the appropriate unsigned
type when porting to a different flat address model.

- `ds_context_alloc_array` takes an element count and a byte width.
  `ds_context_resize_array` takes the live element count and the new
  capacity. Both check byte sizes before calling an allocator. An
  overflow returns NULL, leaves the original allocation intact and
  records `DS_ERR_OVERFLOW` unless last-error recording is disabled.
- `ds_context_alloc_array_extra(ctx, n, extra, width)` checks both the sum
  and the byte count. Use it for arrays with sentinel slots.
  `ds_context_alloc_matrix(ctx, rows, columns, width)` checks both products
  for a contiguous row-major matrix. Pass the original dimensions so the
  caller never evaluates a potentially overflowing product.
- `ds_context_resize` preserves a known live prefix. It uses general
  `realloc` when available. Otherwise it allocates a new block, copies
  the prefix and releases the old block only after success. On arenas
  both blocks consume capacity until reset. Reserve early when possible.
- All seven built-in map backends can grow without general `realloc`.
  Custom maps can declare `DS_MAP_REQUIRES_REALLOC`. The map interface
  and X-fast and Y-fast tries call `ds_map_check_context` before allocating
  their tables. Incompatible contexts return `DS_ERR_UNSUPPORTED`.
  A successful check does not guarantee space for a particular request.
- `ds_context_compatible` says whether memory from one context may be
  released through the other. Moving nodes between containers needs exactly
  that, not the same context object. Priority-queue meld and ordered
  split/join check it.

The ordered interface checks the operations table before allocating.
`for_each` is optional. Its fallback advances the in-order cursor.
`ds_ordered_join` requires disjoint ranges with all the higher keys in
the second map. The Y-fast trie treats only `DS_NOT_FOUND` as a reason
to ask the next bucket. A failed bucket query returns its error. Once
an update has stored or removed a key, a failed rebalance can affect
the cost of later queries without undoing that update.

## Graph distances and callbacks

For an owned graph, check `prev[v]` to distinguish a reachable distance of
`DBL_MAX` from an unreachable vertex. Every reachable vertex except the
source has a predecessor. In a graph view, `HUGE_VAL` denotes absence.
A relaxation that would exceed the finite range or collide with the view's
absence marker reports `DS_ERR_OVERFLOW`. Check the status of
`ds_gview_floyd_warshall` before using its in-place output.

A view must supply stable degrees and valid vertex IDs for one traversal.
A backend failure propagates through the algorithm. A callback returning an
outcome outside its contract gives `DS_ERR_CALLBACK`. For example, a queue
may report `DS_EMPTY` to an ordinary pop, but a ranked search expecting a
known number of hits treats an early empty queue as an error.

## Mutation and failure

[Ownership](ownership.md) describes the two allocation profiles. Where an operation
cannot leave its structure unchanged after a failure, the module's header
says what remains:

| Module | Guarantee |
|---|---|
| `dsa/structures/rtree.h` | R-tree and R*-tree edits preserve all entries on failure. Splits and condensation save the nodes they change. Backing storage can move. |
| `dsa/structures/confluent_list.h` | Release reuses the length field of each node whose last reference is dropped. It needs no allocation. Retain reports reference count overflow. |
| `dsa/structures/automaton.h` | A failed state addition preserves states, transitions and the caller's output ID. Use IDs across mutations. |
| `dsa/structures/graph.h` | A minimum spanning tree requires an empty destination. It remains empty on failure and borrows payloads on success. |
| `dsa/structures/indexed_heap.h` | Failed ID growth preserves key pointers. Reacquire them after successful growth. |
| `dsa/structures/btree.h` | insert stages every required split node before mutation; removal never allocates and clears the removed node owner; equal keys are allowed as distinct intrusive nodes |
| `dsa/structures/treap.h` | insertion never allocates and reports duplicate keys; checked clones preserve topology and release accepted clones on failure |
| `dsa/structures/paged_btree.h` | put and remove prepare every page (splits, borrows, merges) before changing any; pages a failed put took return to the free list |
| `dsa/structures/topology_tree.h` | Direct updates reserve before changing adjacency. A failed reclustering can leave a broken tree. Atomic batches and rebuilds preserve the original object on failure. |
| `dsa/structures/pq_iface.h` | Incremental copying reports completed transfers. Atomic meld preserves both item sets and existing handles on failure. |
| `dsa/structures/pager.h` | `ds_pager_close` keeps dirty pages and can be retried; `ds_pager_discard` drops them |
| `dsa/structures/map_iface.h` | put is all or nothing; removing a present key always succeeds |
| `dsa/structures/yfast_trie.h` | a skipped rebalance leaves a bucket outside its bounds until a later update retries it |
| `dsa/structures/zipper.h`, `dsa/structures/trie_stores.h` | release and destruction never need fresh memory |
| `dsa/structures/trie.h` | All stores provide `next`. Insert and clone propagate store failures and roll back. Clone releases completed payloads through the supplied destructor. Destruction allocates nothing. |
| `dsa/structures/hash_table.h` | A failed resize or bucket insertion preserves all entries and their addresses. A successful resize may replace them. The bucket policy is copied at creation. |
| `dsa/structures/sstable.h`, `dsa/structures/paged_btree.h` | malformed stored data gives `DS_ERR_INVALID`, never a read outside the data; each also has a separate full verification call |
| `dsa/structures/spiral_storage.h` | a put whose growth fails (memory or slot numbers) keeps the key; the table only gets fuller |
| `dsa/structures/inverted_index.h` | a failed add restores every posting list it touched, bits and skip tables included, and removes the terms it created; compaction builds every new list before freeing an old one, so it is all or nothing |
| `dsa/structures/dynamic_connectivity.h` | Direct insertion is all or nothing. A direct deletion can leave a broken graph during replacement. Atomic batches and rebuilds use a second graph and commit only on DS_OK. |
| `dsa/structures/rrb_vector.h` | every update builds a new version; on failure the inputs are unchanged and no clone leaks |
| `dsa/algorithms/delaunay.h` constraints | memory is reserved before any flip; a failure leaves a valid constrained triangulation of the segments already inserted, which are counted; a crossing segment is refused before anything changes |
| `dsa/structures/rank_pairing_heap.h` | update and remove never allocate, so they cannot fail on a queued item |
| `dsa/structures/chromatic_tree.h` | inserts and removes reserve their memory (nodes, a pending slot) before changing anything; rebalancing never allocates in eager mode (the path buffer covers any red-black height), and a deferred rebalance that cannot grow its path returns `DS_ERR_ALLOC` with the tree valid and the work still pending |
| `dsa/structures/top_tree.h` | all memory is taken at init: no operation allocates or fails for lack of memory |
| `dsa/algorithms/planarity.h` | every call allocates its working memory before it starts; an embedding is filled only on success and is otherwise left empty, safe to destroy; a too small certificate buffer gives `DS_ERR_RANGE` with the size needed |
| `dsa/structures/suffix_array.h`, `dsa/structures/r_index.h` | builds are all or nothing: a failed build frees what it took and leaves nothing to destroy |
| `dsa/structures/hollow_heap.h` | an update that cannot allocate its new node changes nothing |
| `dsa/structures/strict_fibonacci_heap.h` | push takes its node, cell and at most two rank records before changing anything; update, remove and meld never allocate (an increase re-inserts the item's own node, and a meld recycles the absorbed heap's rank records) |
| `dsa/structures/fusion_tree.h` | an insert takes every node its splits need before changing anything; remove and the queries never allocate; a bulk load builds the new tree before releasing the old one |
| `dsa/structures/decremental_msf.h` | a deletion that runs out of memory while promoting or recording a replacement leaves an explicit broken state; `ds_dmsf_rebuild` stages a replacement from the remaining edges. Use `ds_dmsf_apply_atomic` for all-or-nothing deletion with replacement IDs |
| `dsa/structures/dynamic_msf.h` | an insertion that cannot get its edge record changes nothing; an update that runs out of memory while rebuilding a deletions-only structure (or recording replacements) leaves an explicit broken state, in which updates return `DS_ERR_STATE` until `ds_dyn_msf_rebuild` stages a fresh forest from the live edges. Use `ds_dyn_msf_apply_atomic` to preserve the original graph and outputs on any update failure |
| `dsa/structures/fibonacci_heap.h` (item heap) | push takes its node before changing anything; pop, update, remove and meld never allocate (consolidation links through a degree table inside the heap) |
| `dsa/structures/ordered_iface.h` fusion-tree backend | split and join build both new trees before releasing the old ones, so a failure leaves both sides as they were |
| `dsa/algorithms/alternating_tm.h` | all or nothing: an error frees everything the exploration took and leaves `*out` unchanged |
| `dsa/algorithms/sdp.h` | a solve takes its memory before iterating; after an error status the solution holds nothing, after any other status it must be destroyed; problems only grow by `ds_sdp_add`, which changes nothing when it cannot |
| `dsa/algorithms/matrix.h` factorizations | they work in place: a failed Cholesky or LU leaves the factorization partly done; determinants and inverses factor a copy, taken before anything else |
| `dsa/structures/ab_tree.h` | every insert and remove, and every split and join, takes all the nodes it may need before changing anything, so each is all or nothing |
| `dsa/structures/ordered_iface.h` (a,b)-tree backend | split and join are the tree's own, all or nothing; they move nodes, so the two contexts must be compatible (`DS_ERR_INVALID` otherwise, with nothing moved) |
| `dsa/algorithms/rdf_canon.h` | adding a quad or parsing a document changes nothing when it fails (a syntax error adds no quad and names the line); a canonicalization that fails (memory, a poison-dataset limit) leaves its result empty |
| `dsa/algorithms/parallel_sim.h` | every call takes its memory before the first round; on failure the outputs are untouched |
| SSTable writers, merges to a sink and LSM exports | A failed write may leave a prefix in the destination. Discard it. Only success returns the final length. |
| `dsa/structures/lsm_tree.h` with a page store | An update that cannot be buffered leaves the tree unchanged. Automatic maintenance may fail after applying the update. A failed merge leaves its inputs readable. Retry a failed flush unless slot publication left the tree broken, in which case reopen it. |
| `dsa/structures/amq_iface.h` images | a load checks the whole image, including a quotient filter's slot structure, so a loaded filter is one its backend could have built; images from another word width are `DS_ERR_UNSUPPORTED` |
| `dsa/structures/wal_store.h` | a failed write or truncation changes nothing; a failed sync leaves its commit pending, and the next write, truncation or sync completes it first (failing, with nothing else changed, while it cannot); a failed checkpoint leaves the log as it was, and a log restart that fails is pending in the same way; after a crash the store opens as of the last completed sync (or the one under way, if its commit record landed) |
| `dsa/structures/fault_store.h` | an injected failure changes nothing; a base-store failure during sync keeps the operations not yet applied for the next sync |
| intrusive containers (`dsa/structures/list.h`, `dsa/structures/stack.h`, `dsa/structures/queue.h`, `dsa/structures/deque.h`, `dsa/structures/dlist.h`, `dsa/structures/ring_list.h`, `dsa/structures/circular_buffer.h`, `dsa/structures/heap.h`, `dsa/structures/bst.h`, `dsa/structures/avl.h`, `dsa/structures/rbt.h`, `dsa/structures/splay_tree.h`, `dsa/structures/treap.h`, `dsa/structures/btree.h`, `dsa/structures/bplus_tree.h`, `dsa/structures/skip_list.h`) | constructors return NULL when memory runs out, releasing what they took; `clone` rolls back every clone it made through `destroy_clone` (`DS_ERR_CALLBACK` for a NULL clone, `DS_ERR_ALLOC` when storage is exhausted); heap and skip list insertion report a failed allocation with nothing changed; `dsa/structures/bplus_tree.h` insertion stages all split nodes and B* scratch space before mutation, and its checked clone rolls back an insertion failure |
| pointer-returning constructors (`dsa/structures/order_statistic_tree.h`, `dsa/structures/bitvector.h`, `dsa/structures/wavelet_tree.h`, `dsa/structures/bloom_filter.h`, `dsa/structures/fenwick_tree.h`, `dsa/structures/segment_tree.h`, `dsa/structures/disjoint_set.h`, `dsa/structures/pairing_heap.h`, `dsa/structures/fibonacci_heap.h`, `dsa/structures/radix_trie.h`, `dsa/structures/aho_corasick.h`, `dsa/structures/hamt.h`, `dsa/structures/art.h`, `dsa/structures/rope.h`, `dsa/structures/bitset.h`, `dsa/structures/str.h`) | return NULL when memory runs out, releasing what they took, as do the clones they offer; `ds_bitvector_build` keeps the old rank directory when the new one cannot be allocated |
| `dsa/structures/hamt.h`, `dsa/structures/art.h`, `dsa/structures/radix_trie.h` | checked insertion prepares every new node, key and layout before publishing; errors preserve keys and values; ART/radix removal may skip optional compression without losing the deletion |
| `dsa/structures/aho_corasick.h` | Addition prepares missing nodes before publishing a path. Compilation and search need no allocations. A duplicate returns its existing ID with `DS_EXISTS`. |
| `dsa/structures/rope.h` | checked append, insert, delete, concat and rebalance prepare a balanced replacement root; errors preserve both inputs; concat rejects incompatible allocation contexts and self-concat |
| `dsa/core/result.h` | operations stage the payload handle and persistent diagnostic sequence; failure preserves inputs and output; callback side effects are outside this guarantee |
| `dsa/core/i18n.h` | registration copies storage before replacing an entry; rendering publishes complete output only on success, including when a formatter ignores a writer failure |
| `dsa/structures/persistent_rbt.h`, `dsa/structures/persistent_trie.h` | checked updates publish a version only on success. A failed allocation, clone or prefix transfer leaves the base unchanged and the output pointer NULL |

## Sources inside the destination

An operation that copies caller data into a container may be given data
that the container itself holds, such as one of a vector's elements or a
part of a string. It reads the source as it was before the call: growth
copies the source into the new block before the old one is freed, and an
operation in place stages it where the move cannot reach. No path
compares pointers into unrelated objects.

The Swiss map writes borrowed inputs into a vacant slot before moving
entries or releasing the old arrays. This works for any key and value
size, even during compaction in caller-owned buffers.

Dynamic maps can use `dsa/core/stage.h` to copy arguments before a move.
The public `ds_stage_t` holds 256 C bytes including alignment padding.
Larger arguments use the context. The fixed coalesced, cuckoo and open
maps reserve an extra entry in their buffer so they can stage large keys
and values without allocating. Their `_buffer_size` functions include
this space and worst-case initial alignment padding. Pass the buffer's
actual size in C bytes immediately after the pointer to `_init_buffer`.
A short buffer returns `DS_ERR_RANGE` before any write to that buffer.

| Module | Operations |
|---|---|
| `dsa/structures/vec.h` | push, append, insert and insert_n, the fill of resize |
| `dsa/structures/array_deque.h` | push_back, push_front, insert, set, push_back_overwrite |
| `dsa/structures/gap_buffer.h` | insert (a stretch on either side of the gap) |
| `dsa/structures/str.h` | append, insert, assign, and the arguments of the formatted appends |
| `dsa/structures/slot_map.h` | insert (a value from `ds_slot_map_get`) |
| `dsa/structures/lru_cache.h`, `dsa/structures/sieve_cache.h` | put (a value peeked from the entry it evicts) |
| `dsa/structures/min_max_heap.h`, `dsa/structures/monotonic_queue.h` | push (one of the heap's ends, the queue's own front) |
| `dsa/structures/rh_map.h` | put, insert and emplace (keys and values read from the map, which moves entries as it places one) |
| `dsa/structures/swiss_map.h`, `dsa/structures/cuckoo_map.h`, `dsa/structures/open_map.h`, `dsa/structures/coalesced_map.h`, `dsa/structures/linear_hash_map.h`, `dsa/structures/extendible_hash.h` | put, insert and emplace (another entry's value as the value or the key, while the table grows or splits) |
| `dsa/structures/map_iface.h` | put on every backend (it reports the backend's own status) |
| `dsa/structures/implicit_treap.h` | insert and set (an element from `ds_itreap_at`), apply (a tag that is an element of the range it updates) |
| `dsa/structures/rope.h` | append and insert may read bytes in the current rope; the old root stays alive until publication |
| `dsa/structures/graph.h` | update_edge keeps data it is given back: the old data is destroyed only when replaced |

## Cursors and handles

| Kind | Valid until | Notes |
|---|---|---|
| map cursors | the next put or remove | initialize both coordinates with `DS_MAP_CURSOR_INIT`. A cursor stores the bucket and entry independently |
| priority-queue handles | their item is popped or removed | |
| priority-queue item pointers (`top`, `item`) | the item leaves; for `DS_PQ_MOVING_ITEMS` backends (packed, weak, hollow), the next modification | |
| ordered-map cursors | the next modification | `ds_ordered_for_each` walks in linear time without allocating a cursor per step |
| SSTable iterators | table close or release of its source | Destroy iterators before closing the table. Cursor views expire when the cursor moves. |
| SSTables opened with `ds_sstable_open_ex` | `ds_sstable_close` | the loaded AMQ filter is owned by the table |
| LSM iterators | the next modification or destruction | Cursor views also expire when the cursor moves. |
| Values from `ds_lsm_get` | mutation or destruction | In out-of-core mode the next lookup also ends the borrow. |
| (a,b)-tree item pointers and cursors | the next insert, remove, split or join | items move within and between leaves; finger searches start from any valid cursor |
| RDF dataset term strings | `ds_rdf_dataset_clear` or destroy | strings live in chunks that never move; the quad array itself may move when it grows |
| RDFC results (canonical form, identifier map) | `ds_rdfc_result_destroy` | copies: the dataset may be destroyed first |
| graph-view workspaces | reuse across calls | one call at a time |
| inverted-index term texts | the index is destroyed | term bytes live in chunks that never move |
| inverted-index posting cursors | the next add, remove or compaction | cursors skip deleted documents |
| inverted-index dictionary cursors | the next add | ordered dictionaries only |
| Result payloads and diagnostic views | the owning handle is released/replaced, unless another handle retains the owner | borrowed payloads additionally require the application owner to remain alive |
| i18n output text | its text handle is destroyed or successfully rendered again | a failed render leaves the previous text intact |
| RRB vector element pointers and iterators | the version is released | versions share nodes; nothing is edited in place |
| rank-pairing heap item pointers | the item leaves | nodes never move, even on increase |
| strict Fibonacci heap handles and item pointers | the item leaves | items live in cells that never move; a decrease below the minimum swaps cells between nodes, not items between cells |
| fusion-tree value pointers (`ds_fusion_get`; for sets, the stored key) | the next insert or remove | values move with their keys inside and between nodes |
| Fibonacci item-heap handles and item pointers | the item leaves | nodes never move, even on increase |
| dynamic-MSF edge ids | the edge is deleted | ids are reused by later insertions |
| SDP solution arrays (`x`, `y`, `z`) | `ds_sdp_solution_destroy` | they belong to the solution, not to the problem |
| chromatic-tree element pointers (get, select, floor, ceiling) | the element is removed | leaves never move; rebalancing rotates internal nodes only |
| top-tree vertex values (`ds_top_value`) | the tree is destroyed | vertex nodes are allocated once |
| planar embeddings and their graph views | `ds_planar_embedding_destroy` | a view also needs its `ds_gview_csr_t` alive |

## Costs

- **Stack depth.** Intrusive, implicit, augmented, ordered-capability,
  Euler-tour and enfilade treaps, the randomized BST, and the visibility
  sweep's status tree use iterative paths even with degenerate shapes.
  Expected logarithmic running time is not a deterministic height bound.
  Other balanced trees and divide-and-conquer routines retain recursion,
  bounded by their structural height or shrinking subproblem; index widths,
  explicit depth limits and fixed Unicode data bound other traversals.
  Generic-trie stores supply `next` for iterative traversal. User callbacks control their own stack use.
  [Mutation and lifetimes](container-lifetimes.md) covers borrowed cursors.
- **Rope.** Nodes form an AVL tree with at most 64 bytes per leaf. Indexing
  and joining use logarithmic tree height; building inserted text is linear
  in its byte length. Split-based edits have a conservative O(log² leaves)
  bound plus copied bytes. Reference counting keeps old paths alive until
  the new root is ready; release follows balanced height.
- **Result logs.** Copying a version retains a payload owner and an immutable
  log state in O(1). Compatible RRB logs concatenate in O(M log_M n), with
  branching M. The flat backend copies snapshot handles in O(n + m). Different
  policies import the right log into the left policy through ordered append.
  See [Result and i18n](result-i18n.md) for composition and backend contracts.
- **Priority queues.** Each operation states a worst-case and an amortized
  (or expected) cost class. Algorithms that take a queue inherit those costs:
  the graph-view `*_with` functions say what that means for Dijkstra, Prim
  and A*.
- **Succinct structures.** The Elias–Fano and rank/select headers give
  practical cost and space formulas, not only asymptotic ones. LOUDS
  navigation costs one or two selects of the chosen rank/select backend.
- **Budgets.** Constructions that can blow up take explicit limits and
  report `DS_ERR_RANGE` when one runs out: the tree-automaton subset
  construction and product (`ds_fta_budget_t`: states, transitions, work)
  and tree transductions (output size); the tree edit distance checks its
  work-table sizes before allocating (`DS_ERR_OVERFLOW`). Where a single
  operation's work is not bounded (dynamization rebuilds),
  counters (`items_built`, `rebuilds`) let callers watch it.
- **Ranking.** The inverted index's ranking visits documents one at a time
  across the query terms' cursors: disjunctive ranking costs one queue
  offer (O(log k) on a binary heap) per document holding a query term;
  conjunctive ranking leapfrogs the cursors with skip-table advances.
  Memory is O(terms + k).
- **Dynamic graphs.** Fully dynamic connectivity costs O(log^2 n) amortized
  per update and O(log n) expected per query, in O(n log n + m) space (one
  Euler-tour forest per level).
- **Succinct trees.** Balanced-parentheses and DFUDS operations cost a
  rank or select of the chosen backend plus one or two excess searches,
  each O(B / 8 + log(n / B)) over blocks of B = 512 bits.
- **Planarity.** The test, its embedding and the embedding check are
  O(n + m); a straight-line drawing is O(n). A Kuratowski certificate costs
  one planarity test per shrinking attempt on graphs that shrink
  geometrically while deletions succeed, which is the usual case; the worst
  case is O(m^2 log m). A maximal planar subgraph costs O((r + 1) log m)
  tests for r rejected edges.
- **Relaxed balance.** Chromatic-tree updates walk one path and never
  rotate, so in deferred mode the height can reach n; rebalancing costs
  O(1) amortized transformations per update, each found by a walk of the
  current height, and eager mode keeps the height of a red-black tree.
- **Dynamic trees.** Top-tree operations cost O(log n) amortized splay
  steps, each calling the cluster callbacks O(1) times. Topology-tree link
  and cut build O(1) clusters per level, O(log n) worst case
  (`ds_topology_tree_work` reports the count), apart from the cluster array
  growing by doubling; path and component aggregates cost O(log n).
- **Worst-case heaps.** The strict Fibonacci heap does O(1) work in the
  worst case for push, decrease and meld (at most one loss, six active root
  and four root degree reductions per decrease) and O(log n) for pop and
  remove; active roots and total loss stay within 2 lg n + 7, the root's
  degree within 2 lg n + 9 and every other degree within 2 lg n + 12.
- **Word-level search.** A fusion-tree node is searched with a constant
  number of word operations plus a sketch gathered bit by bit (at most K - 1
  bits) and a highest-bit search by halving (log w steps); a tree query
  visits O(log n / log K) nodes, and an update recomputes the sketches of
  the O(log n / log K) nodes it changes, O(K^2) each.
- **Decremental MSF.** O(m log m + n log n) to build, O(log^2 n) amortized
  per deletion (expected, through the Euler-tour treaps); a deletion
  reports its replacement edge.
- **Fully dynamic MSF.** O(log^4 n) amortized per insertion or deletion
  (expected, through the deletions-only structures' treaps); the heaviest
  forest edge on a path and connectivity cost O(log n) amortized (splay
  steps of the link-cut tree).
- **Alternating machines.** Time and memory linear in the configurations
  explored and their transitions, times the length of an encoding (the
  windows of the tapes); each configuration is stored once, so a machine
  in space s explores at most its 2^O(s) configurations.
- **Semidefinite programs.** Each interior-point iteration builds the
  Schur matrix in O(m s nnz) for sparse constraint matrices (O(m^2 s^2 +
  m s^3) when dense), factors it in O(m^3) and spends O(s^3) per dense
  block of order s on products, factorizations and the Jacobi eigenvalue
  sweeps of the step lengths; typical problems take 10 to 30 iterations.
  A Jacobi sweep costs O(n^3), and few sweeps are needed once the matrix
  is nearly diagonal.
- **(a,b)-trees.** Insert, remove, rank and select in O(log n) (base a
  logarithms); a finger search O(log d) for a target d items away; join and
  split O(log n). Restructuring is O(1) amortized per update when b >= 2a
  (the tree's split, fusion and share counters show it), not for
  b = 2a - 1. A bulk load is O(n).
- **RDF canonicalization.** First-degree hashing costs O(q log q) for q
  quads, plus hashing the quads' text. Hash N-Degree Quads can take
  exponential time on symmetric blank-node structures: each blank node may
  run it at most `max_node_calls` times (default max(N, 64) for N blank
  nodes sharing hashes), so a run makes at most O(N^2) calls by default,
  each costing its node's quads and permutations; `max_calls` caps the
  total. Past a limit the result is `DS_ERR_RANGE`.
- **Persistent LSM tree.** A sync writes the pending log records (about
  one page per page of records, plus the partly filled page) and syncs
  once. A flush that publishes tables writes a manifest and syncs twice.
  Recovery decodes the log page by page and flushes the recovered memtable.
  With `out_of_core`, writes and reads stream table data in blocks. Opening
  a newly written run reads it back to check its checksum.
- **Merging sorted tables.** A tournament selects the next key among k
  sources. A full scan or compaction of m stored records takes
  O(k + m log(k + 1)) key comparisons and one cursor per input. The count
  includes entries hidden by newer updates and deletion markers.
- **Write-ahead-logged store.** A write costs one log page (plus a header
  page per (page size - 48) / 16 entries) and a sync one header write and
  one log sync. Reads cost an index lookup and one page read; logged pages
  are checked against their CRC. Recovery reads the whole log once. A
  checkpoint copies each logged page home once, syncs the data store, then
  writes and syncs one superblock.
- **qsort.** Bentley and McIlroy's `ds_q_sort` / `ds_qsort` take O(n log n)
  comparisons on typical inputs and O(n) on inputs with few distinct keys,
  with O(log n) stack; like every library qsort an adversary can force
  O(n^2) comparisons (`ds_intro_sort` bounds them).
- **Text indexes.** SA-IS builds a suffix array in O(n). The r-index counts
  in O(m log r) and locates each occurrence in O(log r), in 6r + 1 words
  for r BWT runs; building it needs the full suffix array for a while.
- **Fairness.** CTL checking with k fairness sets costs O(|f| (n + m + n k))
  instead of O(|f| (n + m)), and only the `_fair` witness helpers follow
  the fair semantics.

## Algebraic laws

Augmented structures state the laws their callbacks must satisfy:

- **Combine.** Associativity, whether an identity is needed, and whether the
  output may alias an input. The finger tree calls `combine(out, out, b)`;
  the treaps, link-cut, Euler-tour and topology trees never alias.
- **Reversal.** How the reversed aggregate is kept.
- **Tags.** Lazy tags are uniform per-element actions whose summary update
  agrees with per-element application.
- **Order.** Which order an aggregate follows. Euler-tour aggregates follow
  the current tour, so only order-independent combines are stable across
  link and cut.
- **Roots.** Which operations reroot. Link-cut path operations, link and cut
  all reroot; so do the top tree's link, cut, expose, subtree and path
  search, while `ds_top_evert` reroots on purpose and `ds_top_find_root`
  reports the current root.
- **Clusters.** Top-tree callbacks: compress is associative (not
  necessarily commutative), rake associative and commutative, and reverse
  an involution with reverse(compress(a, b)) = compress(reverse(b),
  reverse(a)); outputs never alias inputs. vertex receives NULL for an
  empty point cluster, so no identity element is needed.

## Outcomes

Statuses distinguish operational outcomes:

- `DS_OK`, `DS_EXISTS` (an insert that replaced an existing value),
  `DS_NOT_FOUND`, `DS_EMPTY` and `DS_STOP` are successes.
- Errors are negative.
- `DS_SUCCEEDED` only says the status is not an error. It does not say that a
  payload exists, so lookups that can miss report `DS_NOT_FOUND` explicitly.

`dsa/core/result.h` carries an explicitly tagged domain value/error, independent
of NULL and diagnostic severity, with owned or borrowed payloads and an ordered
immutable log. Its operational return status remains separate from that domain
outcome. Lightweight status/value pairs are also available. See
[result-i18n.md](result-i18n.md) for lifetimes and composition. The distinctions
below remain the responsibility of the domain payload; the Result layer does
not guess them from diagnostics.

- **Found, absent, could not finish.** Finger-tree lookup returns `DS_OK`,
  `DS_NOT_FOUND` or `DS_ERR_ALLOC` instead of NULL for both of the last two.
  `ds_map_next_status` reports `DS_NOT_FOUND` at the end of a full-width
  map cursor. The [generic iterator](composition.md) uses `DS_STOP` at a boundary.
- **Committed or not.** Prepare-then-commit operations either change
  everything or nothing. Operations that cannot promise that say what
  remains (see the table above).
- **Borrowed, cloned or transferred.**
  - Ordinary finger-tree pushes and pops clone owned elements. The
    `_take` pushes transfer resources only on success. A refused clone
    returns `DS_ERR_CALLBACK`. See [persistent versions](ownership.md#persistent-versions).
  - SSTable values and LSM values point into the structure and are borrowed.
  - `ds_pq_pop` copies the item out.
  - A native meld transfers nodes and their handles. A copying meld
    invalidates only the source handles of items already transferred.
    A backend must leave items intact on failed push or pop and support
    immediate removal of a fresh copy by handle without allocation.
- **Why a run stopped.** Annealing reports its stop reason (iterations,
  temperature, target, callback) and the largest energy correction made
  when move-mode deltas are resynchronized.
- **Certified or claimed.** A planarity answer comes with its proof: an
  embedding that `ds_planar_embedding_check` verifies (Euler's formula per
  component), or a K5 or K3,3 subdivision that `ds_kuratowski_classify`
  verifies by tracing its paths.
- **Exact, numerically qualified, heuristic.**
  - Robust predicates give exact signs within stated input ranges.
  - Weighted matching is exact while integer-mode duals stay in range.
    Its `_ex` entry points report the mode and can require exactness instead
    of silently falling back. Floating mode uses a comparison tolerance,
    not a certified objective-error bound.
  - Markov hitting times are numerical.
  - The TSP heuristics are approximations with stated bounds where they
    exist.

## Addressable array heaps

`ds_min_max_heap_set_move_callback` and `ds_shadow_heap_set_move_callback`
report item placement and movement. Index `(size_t)-1` reports removal,
replacement, clear or destruction. Callbacks update external metadata only;
they must not reenter the heap. Indices alone are not stable handles.

`ds_pq_min_max_ops()` and `ds_pq_shadow_ops()` store pointers to stable,
context-allocated payload nodes in those same heaps. Handles and item pointers
survive priority changes, growth and unrelated removals. Update and removal
use tracked indices, without a linear search. Removed handles are invalid.
Neither backend supplies native meld; the capability's copying fallback applies.
The min-max backend has constant-time top and logarithmic repair/removal.
The shadow backend scans its logarithmic shadow for top; its cost metadata
conservatively allows logarithmic-squared folding during removal. Array growth
can make a push linear. See `examples/addressable_schedulers.c`.

## Streaming SSTables and LSM trees

### Write an immutable table

Use `ds_sstable_writer_create` when you have keys in strictly increasing order.
Add each key and its value or a tombstone, call `ds_sstable_writer_finish`
once, then destroy the writer on either outcome. For existing sorted tables,
`ds_sstable_merge_to` takes the inputs newest first. An equal key in a newer
table hides every older copy. Drop tombstones only when there are no older
tables left to consult.

The [file example](../examples/sstable_reader.c) writes to an unpublished
file. The sink's `write` callback borrows a span of octets for one call.
Append all of them and return `DS_OK`, or return a negative error. A positive
status becomes `DS_ERR_CALLBACK`. The first encoding or delivery error sticks.
Discard the partial image and start over with a fresh writer. A successful
finish supplies the image length. The caller still has to flush, sync as
needed and publish the destination.

The writer retains one data block, restart offsets, the previous key and the
index. Filters add one hash per entry and the backend's construction space.
`max_block_bytes` includes the restart directory. A block can close early,
and each record must fit a block on its own. `max_metadata_bytes` covers the
encoded index and filter together, excluding the footer. Zero selects the
format limit. One encoded table can hold at most `DS_SSTABLE_MAX_LEN`
octets (2,147,483,647), subject to the target's `size_t` range. Neither
setting caps all allocation requests or total memory.

For a custom filter, `ds_amq_check_ops` checks the required functions, declared
traits and image callbacks without allocating. SSTables require both save
and load and a nonzero octet id. Keep the operations table alive and
unchanged while any writer, filter or tree uses it.

### Read by block

`ds_sstable_open_reader` takes an immutable source with an exact-read callback.
Opening reads the entire image in chunks to verify its checksum, then retains
the index and filter. Each cursor owns its block buffer and decoded key.
A table has a separate cursor for point lookups. A returned value lasts until
the next lookup or close. A cursor view lasts until that cursor moves or is
destroyed. A cursor can seek using its own current key or value. A shallow
copy borrows the reader and must not close it.

### Store a mutable catalog

Set `ds_lsm_config_t.out_of_core` and supply a page store as in the
[paged catalog](../examples/paged_catalog.c). Each table has its own pager
with a configurable frame count, map and eviction policy. Flushes and
compactions write completed blocks to unused pages. The tree opens the
new run with the configured read limits before replacing its inputs.
The manifest becomes durable according to the store's sync guarantee.

`max_table_block_bytes` rejects a record too large for a block before it
enters the log. `max_table_metadata_bytes` applies to a whole run, so a flush
or compaction can reach this limit even if each record fits. Size it for
the largest merged table. The tree checks the `memtable_bytes` threshold
after each update against both the live memtable and the pending log.
Recovery carries an unfinished record across page boundaries and ignores an
incomplete final record. Budget separately for the recovered memtable, extent
list, indexes, filters, pager frames and active cursors.

If automatic maintenance fails, the update can already be visible. After a
transient error, retry the failed sync or flush. A successful log sync can
make the updates durable while a table still awaits publication. Retry the
flush even if the memtable is now empty. If a slot write may have taken
effect, `broken` is set and further writes return `DS_ERR_STATE`. Destroy
and reopen the tree to recover the published state.

To hand another reader a standalone copy, use
[`ds_lsm_export_sstable`](../examples/snapshot_catalog.c). It includes pending
updates and skips deleted keys without syncing or flushing the source.
Keep the tree unchanged throughout the scan and use a separate destination.
Passing `NULL` for the options inherits the tree's encoding and filter.
Explicit options can change the encoding and filter while keeping the tree's
order. The destination sink supplies its own size limits.

## Persistent trie storage

`ds_ptrie_config_t.storage` selects byte edges or compressed radix labels.
Both share immutable, reference-counted subtrees and copy an update's path;
the radix backend stores a suffix on each incoming edge and splits/coalesces
labels as keys diverge or disappear. Empty and binary keys remain distinct.
Prefix count, visit, removal, copy and move accept prefixes ending inside labels.
Traversal and release are iterative. Radix path scratch scales with branching
depth; decoded traversal keys still require space for the full key. A node's
ordered child list has one entry per distinct outgoing C byte, at most
256 entries on an eight-bit-byte target.

Checked creation and mutation APIs distinguish missing removals, invalid version
owners, allocation/size failures and clone failures. `clone_value_ex` can return
`DS_OK` with a NULL value, independently of failure. Owned values require a clone
callback; configure only one clone form. All updates publish a new version only
after successful construction; the base remains usable. Versions must be released
through their creating trie before destroying it. Cross-trie prefix copy reads the
source and requires a destination clone for owned values. Synchronize
reference counts externally. Check `ds_ptrie_version_retain` for exhaustion. See
`examples/versioned_routes.c` for the same workflow with both backends.

## History archive and merge contracts

History storage accepts a context, and checked branch/transaction/edit APIs
report allocation failure and ID/time exhaustion. Checked portable import stages
all branches and payloads, validates parent/ID/order relationships, enforces
optional resource limits, and uses configurable ordered maps for ID indexes.
Payload readers can distinguish a successful NULL value from an error.

`history_adapters` provides FILE serialization with sticky I/O errors and transfer
budgets. `fflush` is not a durability barrier; atomic file replacement and fsync
remain the caller's storage policy. The memory archive also accepts a context,
uses allocation contexts, exposes sticky status, and safely appends its own data.

The keyed merge adapter projects semantic keys into a configurable map, supports
four conflict policies or a resolver callback, and reports partial progress.
It merges operations; sequence rebasing and domain-specific three-way snapshots
remain explicit application policies. Retained payload clones are released on
skipped/failed operations even when the clone returns the original address.

`history_catalog` uses three different map/ordered backends to merge inventory
edits, keep a newer target change, serialize, and reopen a NULL payload marker.
