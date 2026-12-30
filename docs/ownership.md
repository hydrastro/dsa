# Ownership model

`dsa` separates container storage from user data ownership.

## Default rule

A container owns only the internal memory it allocates for itself. It does not
own keys, values, payloads, or intrusive nodes unless the API/config says so.

## Configured ownership

Config-based containers may receive destructor callbacks. If a destructor is
`NULL`, that object is borrowed. If a destructor is set, the container owns that
object and will destroy it when replacing/removing entries or destroying the
container.

For config-based hash tables:

- `destroy_key == NULL`: keys are borrowed.
- `destroy_key != NULL`: keys are owned by the table.
- `destroy_value == NULL`: values are borrowed.
- `destroy_value != NULL`: values are owned by the table.

Clone callbacks follow the same rule, without ever duplicating destruction
rights. A part (keys or values) that the table does not destroy is shared by
a clone. A part that the table destroys must have a clone callback: the clone
then owns its own copies. If it does not, `ds_hash_table_clone` refuses
(`DS_ERR_UNSUPPORTED` on the context) instead of letting two tables free the
same pointer; `ds_hash_table_clone_borrowed` makes a clone that owns nothing
and must not outlive the source's entries.

Replacing a value with the same pointer, or passing the already stored key
pointer to `ds_hash_table_insert_take_key`, destroys nothing.

`ds_hash_table_insert_take_key` exists for wrappers that already allocated a key
and need the table to dispose of that key atomically when an update finds an
existing equal key. `ds_string_map_put` uses this so an update needs one
lookup instead of contains-then-insert.

## String map and string set

`ds_string_map_t` owns duplicated string keys and borrows values.

`ds_string_set_t` owns duplicated string keys.

Updating an existing string-map key does not leak the newly duplicated key and
does not store caller-owned key memory.

## Intrusive structures

Intrusive structures store links inside user-provided node structs. The user owns
intrusive node memory unless a destroy callback is passed to the relevant destroy
function.

Destroy callbacks must match the structure's ownership policy. Passing a destroy
callback for stack-allocated or borrowed nodes is a caller bug.

## Persistent versions

A snapshot keeps the parts of a structure that it can still reach. An edit
can share an entire subtree with the previous version. The last reference
to each owned resource releases it. Keep the allocator, callback state and
any borrowed data alive until all versions using them have been released.

### Vectors, finger trees and persistent HAMTs

A version is a small C struct. Use the family's `*_copy` function to keep
a second handle. Assigning the struct directly would skip the reference
count. Pass a fresh output handle to keep both versions or pass the
input handle itself to replace it on success. A split needs two distinct
output handles. An error leaves the input versions unchanged.

| Operation | Who owns the result |
|---|---|
| Vector, RRB vector or finger-tree push | The container clones with `copy_elem` when configured. Plain bytes are copied. |
| Finger-tree `push_front_take` or `push_back_take` | On success the tree owns the resources inside the element. The caller still owns the storage passed to the function. |
| Pop or RRB removal with element output | The caller receives a clone or a plain byte copy. Release an owned clone with the matching destructor. |
| Finger-tree pop with a destructor and no clone callback | Pass NULL to discard the element. Requesting a copy returns `DS_ERR_UNSUPPORTED`. |
| Persistent HAMT put | The map takes ownership of fields with destructors on `DS_OK` or `DS_EXISTS`. Reusing the current key or value pointer in its own field shares that resource across versions. |

A HAMT cannot discover aliases across unrelated entries. Give each owned
field a separate resource. If a key or value is borrowed, its owner keeps
it alive. A missing HAMT removal returns `DS_NOT_FOUND` **and** a copy of
the original map. Release that copy if you supplied a fresh handle.

### Red-black trees and tries

`ds_prbt_root` and `ds_ptrie_root` return borrowed empty versions. Each
successful update returns an owned version. Keep the base and result in
separate variables. The checked update functions set the output pointer to
NULL on failure. For red-black tree insertion, `DS_EXISTS` also gives you
an owned version containing the replacement value.

A configured clone makes a new key or value. Without a clone the pointer
is borrowed. A destructor requires a clone. Copying a prefix from a trie
with owned values requires a clone in the destination trie. See the
[versioned routes](../examples/versioned_routes.c) and
[fan limits](../examples/versioned_limits.c) examples.

Check `*_version_retain` before storing an additional reference. Release
each owned reference through the creating container before destroying the
container. A reference count at its limit returns `DS_ERR_OVERFLOW`.
When versions share nodes, synchronize retain, update and release across
the whole set of versions. Separate locks per handle cannot protect shared
counts. See [mutation and lifetimes](container-lifetimes.md).

## History timelines

`ds_history_branch_insert_at` takes ownership of the operation payload. The
payload is released through `destroy_payload` when the operation is deleted or
when the history is destroyed.

Snapshots returned by `snapshot_at` are owned by the caller and must be released
with `ds_history_snapshot_destroy`.

Serialized/deserialized payload ownership remains adapter-defined: the history
module owns operation objects, but payload construction/destruction is delegated
to the adapter callbacks.

## Context-backed allocators

`ds_context_t` controls memory allocation for context-aware modules. Arena and
pool allocators have stricter behavior than `malloc`:

- arena realloc of an existing pointer is unsupported and returns `NULL`;
- pool allocation only supports fixed-size blocks;
- pool frees reject pointers outside the pool and double-free attempts (in
  O(1) unless the block's data happen to look like a free block's mark);
- debug allocator statistics expose allocation counts and sizes.

An allocator can supply `alloc` and `free` alone. Set `calloc` and `realloc` to
NULL and omit `DS_RESOURCE_REALLOC`. `ds_context_calloc` can allocate and clear
bytes, and `ds_context_resize` can allocate, copy and release. A direct call
to `ds_context_realloc` still needs the callback. A resizing fallback needs
space for both allocations during the copy. A fixed pool must also accept
the new block size. Check the traits required by custom backends.

Every allocating container uses `ds_context_t`. Pass a context to its constructor
(or configuration), or pass NULL for the default context. The selected context
is borrowed and must outlive the container, its copies and returned owned buffers.
Clones retain their source context unless their API explicitly accepts a new
owner. Nested structures inherit the enclosing structure's context: a wavelet
tree's bitvectors and a trie's child stores have the same allocation policy.

`ds_context_use_allocator_functions` adapts an external pair of allocation and
release functions at the application boundary. It adds a size header to support
allocate/copy/release resizing. The adapter state and context must outlive all
allocations made through them. Containers themselves only see the context.

## Allocation failure

Failure reporting and rollback guarantees belong to each operation. An
adapter inherits the guarantees of its backend; check its header before
assuming that a failed call leaves every part unchanged.

**Status-returning APIs.** An operation that returns
`ds_status_t` reports allocator exhaustion as `DS_ERR_ALLOC` and size
arithmetic that does not fit as `DS_ERR_OVERFLOW`. Unless its header says
otherwise, a failed operation leaves the structure unchanged and usable.
Where that cannot hold, the header states exactly what remains, for example:

- `dsa/structures/topology_tree.h` reserves cluster slots and work lists for the
  re-clustering bound before committing; if a commit still fails it marks
  the tree broken, queries report it, and `ds_topology_tree_rebuild`
  restores it from the adjacency;
- `dsa/structures/paged_btree.h` prepares every page a split needs before changing any;
- `dsa/structures/pq_iface.h`'s copying meld stops at the failing item with both queues
  valid and every item in exactly one of them;
- `dsa/structures/pager.h`'s `ds_pager_close` keeps the pager and its dirty pages alive
  when a write fails, so the close can be retried, and `ds_pager_discard`
  drops them explicitly.

Release paths are written not to need fresh memory: the trie child stores,
for instance, fall back to visiting children in place when they cannot
take a snapshot. A release path that still allocates says what it does on
failure.

**Pointer, boolean and void APIs.** Constructors return NULL on allocation
failure. A return type alone does not imply an infallible allocator. Checked insertion is available for the heap, skip list, B-tree, treap,
B+ tree (including B*), HAMT, radix trie and ART; Aho-Corasick also has checked
add, compile and query functions. Rope edits have checked variants. These
prepare allocations before changing existing content. Pointer, boolean and void forms
cannot distinguish all operational failures from ordinary conditions; use a
status-returning form when that distinction matters.

An operation whose header explicitly assumes allocation success
requires an allocator that handles exhaustion itself. Do not infer a stronger
failure guarantee for an adapter than its underlying operation provides.

ART and radix-trie deletion may keep a larger layout or unary node when
optional compression cannot allocate. The key is still removed. Rope edits
share immutable AVL subtrees while preparing a replacement root; a failed edit
leaves the old root intact. The rope's public node fields are read-only, and
concatenation requires compatible contexts (`ds_context_compatible`).

**Allocator limits.** A fixed pool can refuse an oversized request even
with free slots. An arena can grow a container by allocating another
block, but the original block still consumes space until reset. Either
limit can surface as `DS_ERR_ALLOC`. Custom maps can request general
resizing through `DS_MAP_REQUIRES_REALLOC`. The caller can check that
requirement before allocating.

**Other failures.** I/O errors (including `DS_ERR_IO` from POSIX stores),
integer overflow
(`DS_ERR_OVERFLOW`), ownership mismatches (`DS_ERR_INVALID` or
`DS_ERR_UNSUPPORTED`, e.g. an element destructor without a copy function
where values are shared) and unsupported operations are reported in their
own right, independently of allocation failure.

## Lookup return values

- Intrusive containers with a `nil` sentinel return that sentinel for an absent
  result from search/min/max/peek queries. Test against the container's `nil`
  field rather than `NULL`.
- Value-mapping APIs (`hash_table`, `trie`, `radix_trie`, `hamt`, `art`,
  `string_map`) offer pointer-returning lookups. A NULL result can mean either an absent
  key or a stored NULL value; use a status-returning lookup to distinguish them.
- Index-returning succinct structures (`bitset`, `bitvector`, `wavelet_tree`)
  return a published `DS_*_NPOS` constant when no position satisfies the query.

## Unicode scratch storage

Normalization, case folding and case mapping allocate their temporary code-point
sequences through the destination string's allocation owner. Growth checks size
overflow and uses allocate/copy/release, so an allocator without realloc can
serve these operations. Sanitization uses the destination context; folded
search uses the searched string's context for both temporary strings.
Self-slicing uses overlapping assignment without a temporary allocation. An arena retains released blocks until reset; budget
for intermediate buffers as well as the final text. See
[arena_text.c](../examples/arena_text.c).
