# Choosing a container

A packet receiver with a fixed memory budget and a server that keeps several
versions of a routing table need different guarantees. Start with the operation
that constrains your design. The [catalog](catalog.md) links to the full APIs.

## Sequences

| Workload | Start with | What to budget for |
|---|---|---|
| Sequential reads and appends | [Vector](../include/dsa/structures/vec.h) | Contiguous storage. Growth can move every element. Reserve before borrowing addresses. |
| A fixed window that drops old samples | [Array deque](../include/dsa/structures/array_deque.h) | Supply slots once. Overwrite operations report the displaced item. The window can wrap. |
| Remove a known record without moving its neighbours | [Intrusive doubly linked list](../include/dsa/structures/dlist.h) | Embed links in each record. Keep the records alive and at fixed addresses. |
| Retain snapshots and update by index | [Persistent vector](../include/dsa/structures/persistent_vector.h) | Share subtrees, pay for copied paths and retain each version you still read. |
| Concatenate or split immutable sequences | [RRB vector](../include/dsa/structures/rrb_vector.h) | Relaxed nodes carry sizes. A split or join rebuilds the boundaries. |
| Search by a cumulative measure, such as a text offset | [Finger tree](../include/dsa/structures/finger_tree.h) | Define an associative measure and account for the cost of combining it. |

For a queue of measurements, see [a four-slot sensor window](../examples/sensor_window.c).
For saved states, see [sharing and editing sequences](../examples/persistent_sequences.c).

## Hash maps

Use [ds_map_t](../include/dsa/structures/map_iface.h) to substitute a backend
inside another structure. The default is Robin Hood hashing. Use the
[generic hash table](../include/dsa/structures/hash_table.h) when the application
needs pointer ownership hooks or its own bucket store.

| Operations table | A reason to use it | Cost to watch |
|---|---|---|
| `ds_map_rh_ops()` | General-purpose probing with a simple layout | Insertion and deletion can shift entries along a probe run. |
| `ds_map_swiss_ops()` | A small fingerprint filters candidates before key comparison | Full key comparison still resolves matches. Deletions can leave tombstones. |
| `ds_map_cuckoo_ops()` | A fixed bound on the number of candidate locations for lookup | Displacement, a stash and possible rebuilds make writes more expensive. |
| `ds_map_linear_hash_ops()` | Spread growth over individual bucket splits | An uneven hash distribution can produce long bucket searches. |
| `ds_map_extendible_ops()` | Split a crowded bucket using additional hash bits | Directory doubling can be a large allocation. |
| `ds_map_coalesced_ops()` | Keep collision chains inside one table | Following links costs reads. Overflow space competes with the rest of the table. |
| `ds_map_open_ops()` | Double hashing with Robin Hood placement | Probe sequences can visit distant slots. Reuse or compact tombstones. |

The expected constant-time estimates assume a suitable hash and bounded
hash and equality costs. For a string key, include the work of reading the
string. Equal keys must hash equally. None of these seven operations tables
advertises `DS_MAP_STABLE_VALUES`. Copy a result you need past an edit.
All seven support concurrent lookup on a published, unchanged map with
thread-safe callbacks. That permission covers lookup only.

### Ordered keys

For unsigned long keys, [ds_ordered_t](../include/dsa/structures/ordered_iface.h)
supports floor, ceiling, select, split and join. A value size of zero selects
set semantics. This is also the bucket interface for a Y-fast trie.

| Backend | Useful property | Update or split cost |
|---|---|---|
| Sorted array | Dense, ordered scans over small buckets | Insertion and removal can move a linear suffix. Splits copy entries. |
| Treap | Split and join move nodes without allocating | Expected logarithmic height. Unfavourable priorities can produce a long path. |
| (a,b)-tree | Balanced height and logarithmic rank operations | Split and join reserve nodes before editing. |
| Fusion tree | Word-level sketches accelerate searches within nodes | Split and join rebuild by copying entries. |

The treap and (a,b)-tree require compatible allocation contexts to transfer
nodes. The other two copy between contexts. The [predecessor example](../examples/predecessor_buckets.c)
shows how the bucket policy affects a larger index.

## Priority queues

A `ds_pq_handle_t` addresses one live item. A pointer returned by `ds_pq_top`
or `ds_pq_item` borrows its current storage. Retain the handle and ask for the
pointer again after an update. The [operations table](../include/dsa/structures/pq_iface.h)
exposes worst-case and amortized bounds for the individual operations.

| Backend family | A reason to choose it | Tradeoff |
|---|---|---|
| Binary or quaternary | A practical starting point for an addressable queue | Each item has a separate node. Reserving the pointer array bounds relocation work. |
| Packed or weak | Store payloads in the array with separate handle cells | Slot addresses change. The weak heap also stores a reverse bit per slot. |
| Min-max or shadow | Use the same queue interface with stable payload nodes | The concrete min-max heap exposes both ends. Shadow top can scan a logarithmic buffer. |
| Binomial or leftist | Native logarithmic meld with structured trees | Binomial handle updates can cost quadratic work in the tree height. |
| Weight-biased leftist, skew or randomized | Simple meldable trees | Check the specific bound. Some depend on amortization or randomness, and some updates have linear worst cases. |
| Pairing | Constant-time push and native meld, even across allocation owners | A pop can do linear work in one call. |
| Hollow | Amortized constant-time decrease with records separate from nodes | Values can move and traversal visits allocated node slots. |
| Rank-pairing (types 1 and 2) or Fibonacci | Amortized constant-time decrease with stable payload addresses | A pop can consolidate many roots. |
| Strict Fibonacci | Worst-case constant push, decrease and meld, logarithmic pop | More bookkeeping per item. Measure the actual cost on your target. |

### Transferring jobs

Both queues must store the same item representation. The destination supplies
the ordering. Here `n` is the number of source jobs.

| Mode for `ds_pq_meld_ex` | Policy | Existing source handles |
|---|---|---|
| `DS_PQ_MELD_NATIVE` | Require a compatible backend, comparator, user data and allocation policy. Otherwise return `DS_ERR_UNSUPPORTED`. | Survive and move with their items. |
| `DS_PQ_MELD_COPY` | Transfer one item at a time. On failure, `out_moved` counts committed jobs. | Expire for transferred jobs only. |
| `DS_PQ_MELD_AUTO` | Use native transfer when available, otherwise incremental copy. | Follow the chosen path. |
| `DS_PQ_MELD_ATOMIC` | Use native transfer when available, otherwise stage a reversible copy. The count is zero or `n`. | Survive failure. On copying success all expire. |

An atomic copy reads the source in backend order. It needs one temporary
handle per source item, a fresh empty source instance and capacity for the
copied jobs at the destination. If a push fails, the destination removes
new handles in reverse order. The destination must advertise
`DS_PQ_REVERSIBLE_PUSH` and support those removals without allocating.
If this guarantee or source iteration is missing, a nonempty atomic copy
returns `DS_ERR_UNSUPPORTED`. An error preserves both item sets and the
old handles when backends honour their contracts.
Capacity, tied-item order and borrowed addresses can change. If tied jobs
must keep their original order, include a sequence number in the comparator.

See [transferring jobs between heaps](../examples/meld_queues.c).

## Dynamic graphs and forests

| Need | Choose |
|---|---|
| Connect components without deleting edges | [Disjoint sets](../include/dsa/structures/disjoint_set.h) |
| Undo a suffix of unions | [Rollback union-find](../include/dsa/structures/rollback_union_find.h) |
| Insert and delete edges in a general undirected simple graph | [Dynamic connectivity](../include/dsa/structures/dynamic_connectivity.h) |
| Maintain path and component aggregates in a degree-three forest | [Topology tree](../include/dsa/structures/topology_tree.h) |

For a single edge, direct updates avoid a second graph. A failed replacement
search during a deletion or a failure after a topology edit can leave a
broken object. Checked connectivity and component-size queries report
`DS_ERR_STATE` in that case, preserving the output. Rebuild uses the stored
edges or adjacency as the source of truth. If rebuilding fails, the original
object remains available for another attempt.

For a change such as replacing a route, send an array of `ds_edge_edit_t`
to `ds_dc_apply_atomic` or `ds_topology_tree_apply_atomic`. Both perform edits
in order on a separate object. Only `DS_OK` commits. Even `DS_EXISTS` or
`DS_NOT_FOUND` aborts the whole batch. The optional failure index equals the
rejected edit's zero-based position, or the batch length on success or a
failure during setup. An empty batch uses no temporary storage.

The graph pays for fresh forests, a scan of edge slots and reinsertion of
each live edge before applying the edits. The topology tree copies vertex
values and adjacency and builds a new hierarchy. Each path holds both
objects until commit. A successful change can select a different spanning
forest or replace cluster identifiers. Keep access exclusive, and use
side-effect-free aggregate callbacks. The transaction covers the object.
It cannot undo external callback effects or reclaim space from an arena
whose free operation does nothing.

For weighted networks, [replacing cables](../examples/network_maintenance.c)
uses `ds_dyn_msf_apply_atomic`. It copies the edge slots and free list,
applies all edits in order, and builds one forest from the final records.
A deletion can release an ID for immediate reuse by a later insertion.
For a fixed edge set, `ds_dmsf_apply_atomic` stages a fresh forest and
replays deletions in order so it can report each replacement edge.
Both publish the optional output array only on success. A rejected edit
reports its index. Setup or final build failures report the batch length.
Each rebuild also stages a second forest, so a failed recovery can be
retried. Use the individual updates when a second forest would cost too
much memory and recovery from the live edge set is acceptable.

See also [replacing a route](../examples/route_update.c).
