# Examples

Each C file is a complete program. Build them with `make examples`, then run a
binary from `build/examples/`. They link to the same library as an application.
The source is deliberately small enough to read alongside its public headers.

## Starting points

| Example | Demonstrates |
|---|---|
| [sensor_window.c](sensor_window.c) | Keep a fixed ring of readings and compute their mean without allocating. |
| [signal_bands.c](signal_bands.c) | Match a reading to a threshold with a Y-fast trie, Swiss tables and an arena. |
| [fft_workspace.c](fft_workspace.c) | Reuse caller-owned memory for a forward and inverse FFT. |
| [arena_text.c](arena_text.c) | Unicode normalization using a fixed arena, including scratch buffers. |
| [getting_started.c](getting_started.c) | A growable vector, ordering and cleanup. |
| [intrusive_list.c](intrusive_list.c) | Links embedded in application records. |
| [container_contexts.c](container_contexts.c) | One explicit allocation owner across container families. |
| [intrusive_sequences.c](intrusive_sequences.c) | Callbacks, traversal and owned clones for intrusive sequences. |
| [frame_checksum.c](frame_checksum.c) | Compute one CRC-32C over separate header and payload octets. |
| [octet_keys.c](octet_keys.c) | Fingerprint a packet and stop at its first record marker. |
| [sparse_wavelet.c](sparse_wavelet.c) | Count packets and find a device's second transmission using a fixed arena. |
| [hash_table_config.c](hash_table_config.c) | Hashing, equality and ownership policies. |
| [composed_callbacks.c](composed_callbacks.c) | Nullable hash/trie values and callback policies. |
| [graph_queues.c](graph_queues.c) | Graph algorithms with different priority-queue backends. |
| [meld_queues.c](meld_queues.c) | Preserve handles in a native meld or transfer a batch atomically across queue backends. |
| [stream_totals.c](stream_totals.c) | Filter, widen and sum sensor readings without an intermediate collection. |
| [scan_workspace.c](scan_workspace.c) | Size a typed scratch array and compute packet offsets in place. |
| [network_maintenance.c](network_maintenance.c) | Replace weighted edges atomically and read the cost of the new forest. |
| [route_update.c](route_update.c) | Replace a route atomically and distinguish a failed query from disconnection. |
| [result_validation.c](result_validation.c) | Independent validation, typed payloads and selectable diagnostic logs. |
| [result_ownership.c](result_ownership.c) | Shared subviews and preserving output on allocation failure. |
| [worker_reports.c](worker_reports.c) | Keep separate reports for two jobs and resume delivery when the display fills. |
| [module_diagnostics.c](module_diagnostics.c) | Typed module diagnostics, bounded buffers and explicit truncation. |
| [error_causes.c](error_causes.c) | Owned native errors and preserved causes in a Result. |
| [result_i18n.c](result_i18n.c) | Owned domain Results, accumulated diagnostics and rendering. |
| [localized_catalog.c](localized_catalog.c) | Catalog import/export and explicit locale policies. |
| [versioned_limits.c](versioned_limits.c) | Keep two sets of fan limits in one arena with checked red-black tree updates. |
| [versioned_routes.c](versioned_routes.c) | Persistent trie versions with byte and radix backends. |
| [history_catalog.c](history_catalog.c) | Keyed operation merge and portable file archives. |
| [paged_catalog.c](paged_catalog.c) | Flush, compact and reopen a page-backed LSM tree. |
| [snapshot_catalog.c](snapshot_catalog.c) | Export the current live keys and read them after releasing the tree. |
| [sstable_reader.c](sstable_reader.c) | Stream sorted records to a file and read them back by block. |
| [interference_patterns.c](interference_patterns.c) | Bounded classical quantum-algorithm simulations. |

## File examples

Choose output paths you are happy for these demonstrations to create or replace:

```sh
./build/examples/sstable_reader build/example.sst
./build/examples/paged_catalog build/example.pages
./build/examples/history_catalog build/example.history
./build/examples/localized_catalog build/example.tsv
```

`localized_catalog` also runs without a path. See each program's usage message
for its arguments. The other examples run without command-line arguments.

## All programs

| Program | Program | Program |
|---|---|---|
| [addressable_schedulers](addressable_schedulers.c) | [allocation_errors](allocation_errors.c) | [allocators](allocators.c) |
| [alternation](alternation.c) | [arena_text](arena_text.c) | [art_dictionary](art_dictionary.c) |
| [avl_set](avl_set.c) | [binary_key_maps](binary_key_maps.c) | [bounded_ranges](bounded_ranges.c) |
| [byte_visitors](byte_visitors.c) | [composed_callbacks](composed_callbacks.c) | [composed_ranges](composed_ranges.c) |
| [constrained_mesh](constrained_mesh.c) | [container_contexts](container_contexts.c) | [controller_map](controller_map.c) |
| [crash_recovery](crash_recovery.c) | [dense_graph](dense_graph.c) | [deployment_rules](deployment_rules.c) |
| [durable_log](durable_log.c) | [dynamic_clusters](dynamic_clusters.c) | [dynamic_graph](dynamic_graph.c) |
| [error_causes](error_causes.c) | [evolving_network](evolving_network.c) | [executor_prefixes](executor_prefixes.c) |
| [failing_links](failing_links.c) | [fft_workspace](fft_workspace.c) | [filter_sizing](filter_sizing.c) |
| [filtered_tables](filtered_tables.c) | [finger_tree](finger_tree.c) | [forest_actions](forest_actions.c) |
| [frame_checksum](frame_checksum.c) | [getting_started](getting_started.c) | [graph_bounds](graph_bounds.c) |
| [graph_queues](graph_queues.c) | [hash_table_config](hash_table_config.c) | [heap_priority_queue](heap_priority_queue.c) |
| [history_catalog](history_catalog.c) | [integer_recurrences](integer_recurrences.c) | [interference_patterns](interference_patterns.c) |
| [intrusive_indexes](intrusive_indexes.c) | [intrusive_list](intrusive_list.c) | [intrusive_policies](intrusive_policies.c) |
| [intrusive_sequences](intrusive_sequences.c) | [jellyfish_body](jellyfish_body.c) | [key_agreement](key_agreement.c) |
| [localized_catalog](localized_catalog.c) | [matching_policy](matching_policy.c) | [meld_queues](meld_queues.c) |
| [module_diagnostics](module_diagnostics.c) | [nearest_regions](nearest_regions.c) | [network_maintenance](network_maintenance.c) |
| [octet_keys](octet_keys.c) | [ordered_policies](ordered_policies.c) | [owned_buffers](owned_buffers.c) |
| [owned_elements](owned_elements.c) | [owned_list_clone](owned_list_clone.c) | [paged_catalog](paged_catalog.c) |
| [parallel_rounds](parallel_rounds.c) | [persistent_hamt](persistent_hamt.c) | [persistent_sequences](persistent_sequences.c) |
| [persistent_trie](persistent_trie.c) | [planar_graphs](planar_graphs.c) | [predecessor_buckets](predecessor_buckets.c) |
| [ranked_search](ranked_search.c) | [relaxed_balance](relaxed_balance.c) | [release_delta](release_delta.c) |
| [repetitive_text](repetitive_text.c) | [result_i18n](result_i18n.c) | [result_ownership](result_ownership.c) |
| [result_validation](result_validation.c) | [route_update](route_update.c) | [scan_workspace](scan_workspace.c) |
| [search_index](search_index.c) | [search_outcomes](search_outcomes.c) | [sensor_window](sensor_window.c) |
| [sequence_containers](sequence_containers.c) | [sequence_policies](sequence_policies.c) | [set_families](set_families.c) |
| [shared_projects](shared_projects.c) | [shared_routes](shared_routes.c) | [signal_bands](signal_bands.c) |
| [signed_datasets](signed_datasets.c) | [snapshot_catalog](snapshot_catalog.c) | [sparse_wavelet](sparse_wavelet.c) |
| [sstable_reader](sstable_reader.c) | [stable_merge](stable_merge.c) | [storage_stack](storage_stack.c) |
| [stream_totals](stream_totals.c) | [string_map](string_map.c) | [succinct_structures](succinct_structures.c) |
| [succinct_trees](succinct_trees.c) | [symbol_sort](symbol_sort.c) | [text_editing](text_editing.c) |
| [text_index](text_index.c) | [versioned_limits](versioned_limits.c) | [versioned_routes](versioned_routes.c) |
| [word_sets](word_sets.c) | [worker_reports](worker_reports.c) | [worst_case_heap](worst_case_heap.c) |
