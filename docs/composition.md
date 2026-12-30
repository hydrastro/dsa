# Iteration and working memory

The [temperature example](../examples/stream_totals.c) filters out missing
readings, widens the remaining integers and sums them. It keeps one temporary
sample and a running total. Changing the source from an array to a vector
only changes how the first cursor is initialized.

## Walking a source

Start with fresh storage for [`ds_iter_t`](../include/dsa/core/iter.h). Every
successful move publishes one `item`. Its `index` is zero-based in the
current stream. After filtering, the first accepted item has index zero
regardless of its original location. `value` may be NULL, so use the status
to decide whether the move succeeded.

```c
#include <dsa/core/iter.h>

ds_status_t walk_samples(const int *samples, size_t count,
                         ds_iter_visit_fn visit, void *user) {
  ds_iter_t it;
  ds_status_t st = ds_iter_array(&it, samples, count, sizeof(*samples));
  if (st != DS_OK) {
    return st;
  }
  st = ds_iter_for_each(&it, visit, user);
  (void)ds_iter_destroy(&it);
  return st;
}
```

| Call | Item or completion | End or early stop |
|---|---|---|
| `ds_iter_next`, `ds_iter_prev` | `DS_OK` publishes an item | `DS_STOP` at the boundary |
| `ds_iter_find` | `DS_OK` leaves the match current | `DS_NOT_FOUND` on exhaustion |
| `ds_iter_for_each` | `DS_OK` after all visits | `DS_STOP` when the visitor asks to stop |
| `ds_reduce_iter` | `DS_OK` writes the reduction | An empty stream yields the identity |

A source error stays with the cursor until destruction. A visitor can stop
early or return an error. The current item has been consumed and the next
move can resume. A missing capability returns `DS_ERR_UNSUPPORTED`.
A callback must not reenter its active cursor.

A cursor sits between items. After reading item 3 with `next`, a `prev`
reads item 3 again. To traverse an indexed source backwards, seek to
`it.length` and call `ds_iter_prev`. A seek to zero returns to the start.
Check `it.traits` for `DS_ITER_SIZED`, `DS_ITER_BIDIRECTIONAL`,
`DS_ITER_INDEXED` and `DS_ITER_MUTABLE`. Indexed sources support all three
navigation capabilities. A size gives the total length at initialization.
`it.position` gives the current gap.

## Source adapters

| Source | Entry point | Navigation and views |
|---|---|---|
| Array | `ds_iter_array`, `ds_iter_array_mut` | Indexed by element stride. Keep the array alive. |
| Vector | `ds_vec_iter_init`, `ds_vec_iter_mut` | Indexed. Keep the size and backing storage unchanged. |
| Intrusive lists | `ds_list_iter_init`, `ds_dlist_iter_init` | Forward or doubly linked. `node` points to the embedded link. |
| B+ and B* trees | `ds_bplus_tree_iter_init` | Bidirectional through linked leaves. `node` points to the intrusive record link. |
| Hash maps | `ds_map_iter_init` | Sized traversal in backend order. Keys and values borrow the table's bytes. |
| Generic hash table | `ds_hash_table_iter_init` | Newest first. Application pointers have no declared byte size. |
| Ordered maps | `ds_ordered_iter_init` | Increasing unsigned long keys. In set mode the key is also the value. |
| Priority queues | `ds_pq_as_iter` | Backend order. All built-ins support a sized walk. A custom backend can omit iteration. |
| Persistent and RRB vectors | `ds_pvec_as_iter`, `ds_rrb_as_iter` | Indexed. Retain the version. An optional caller-owned leaf cache can accelerate adjacent reads. |
| SSTable | `ds_sstable_as_iter` | Starts at the first stored record, including tombstones. Inspect the native cursor's `tombstone` flag. |
| LSM tree | `ds_lsm_as_iter` | Starts at the first live key. Merges sources and hides older versions and deletions. |

The ordered-map adapter uses the backend's `next`. The treap and (a,b)-tree
step by rank. For a full walk of either one, `ds_ordered_for_each` uses a
linear traversal. Priority queues expose each live item once. Use `pop` if
you need priority order and can consume the queue.

For an SSTable or LSM tree, initialize a native iterator first. The adapter
borrows it exclusively and starts from the beginning on its first advance.
Underlying reads can fail or need buffers. Destroy the generic cursor, then
the native iterator. Use the native API directly to start at a lower bound.
Both native cursors accept the current key or value as the next seek key.
After a read error the LSM cursor drops its current view and `next` repeats
the error until `first` or `seek` repositions it.

To save the same live entries in key order, pass an append callback to
[`ds_lsm_export_sstable`](../examples/snapshot_catalog.c). It consumes the
merged view directly, including pending replacements and omitting deleted
keys. See [streaming storage](contracts.md#streaming-sstables-and-lsm-trees)
for memory costs and cleanup after a failed write.

For the low-level map walk, initialize `ds_map_cursor_t` with
`DS_MAP_CURSOR_INIT`. Each coordinate has a full `size_t`. Pass its address
to `ds_map_next_status` until `DS_NOT_FOUND`. The key and value outputs
change only on `DS_OK`. See [copying an inventory](../examples/history_catalog.c).

## Combining cursors

- `ds_iter_filter` keeps the items accepted by a checked predicate.
- `ds_iter_map` runs a checked transform. Its output is read-only. Scratch
  supplied to the transform must stay alive while the output is being used.
- `ds_iter_chain` consumes the remaining items of its first input and then
  its second. The two inputs must have independent cursor state.

These adapters are lazy and forward-only. Each borrows its inputs at their
current positions. Advance only the outer cursor. Destroy it before its
inputs, even after an error. Do not copy a live cursor. `ds_iter_init` also
accepts a cleanup callback for custom sources. It runs once at destruction.

Built-in chains, maps and filters keep the return path in the cursors
the caller already supplied. A pull uses constant call stack and allocates
nothing, even when the number of stages depends on the input. Each visited
stage still takes work, and a filter can pull multiple items. Budget any
stack needed by application callbacks and custom sources separately.

A view expires when its cursor moves or is destroyed. Copy any bytes you
need longer. The only write channel is `item.writable` on an explicitly
mutable source. Keep structural links, keys, sizes and allocation addresses
unchanged. Check [mutation and lifetimes](container-lifetimes.md) for the
underlying container's rules.

## Budgeting for scratch space

The size queries give **element counts**. Allocate an array of the indicated
type and pass its length to the matching `_with_workspace` function. Use the
same length, monoid and executor settings for both calls. The workspace must
be aligned for the element type and separate from inputs, outputs and the
identity. A zero requirement permits NULL. The algorithms use the supplied
storage exclusively. Budget separately for application callbacks and the
executor.

| Query | Unit | Nonempty input of length `n` |
|---|---|---|
| `ds_fft_workspace_size` | `ds_complex_t` | Zero for powers of two. Other lengths use convolution vectors and a chirp. |
| `ds_scan_hillis_steele_workspace_size` | Monoid element | Zero for one item. Otherwise `n`, or `2n` for more than two items with a custom executor. |
| `ds_scan_blelloch_workspace_size` | Monoid element | `p + 1 + t` where `p` is the next power of two at least `n` and `t` is the first round's task capacity. |
| `ds_pram_list_rank_workspace_size` | `size_t` | `4n` plus one flag per task, rounded up to whole storage elements. |
| `ds_pram_find_roots_workspace_size` | `size_t` | `2n` plus the same flag space. |

Check the returned status before reading the size. Overflow returns
`DS_ERR_OVERFLOW`. A short workspace returns `DS_ERR_RANGE` before any
task runs. If a submission fails, output arrays and totals remain unchanged.
Scratch contents can change. Independent calls can reuse the same storage
after the preceding call returns.

For five packet lengths, sequential Blelloch needs eight padded positions,
one total and one task temporary. The [packet example](../examples/scan_workspace.c)
provides ten `size_t` elements and converts the lengths to starting offsets
in place.

The sequential `ds_reduce_iter` expects non-NULL values of exactly
`monoid.elem_size` bytes. It consumes in order, copying each value before
combining. Supply `DS_SCAN_SCRATCH_ELEMS` typed elements through
`monoid.scratch` to bound temporary storage even for large elements.
An error preserves the destination and may have advanced the input.
