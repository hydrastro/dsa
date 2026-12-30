# dsa

DSA is a library of data structures and algorithms in C. It includes everyday
containers such as vectors and hash tables, along with trees, tries, graphs,
text indexes, persistent containers and storage structures. There are algorithms
for sorting, searching, strings, graphs, geometry and numerical work too. The
[module catalog](docs/catalog.md) lists what is available.

The idea is to give you control over how those pieces work together. You can
choose a trie's child store, a graph algorithm's priority queue, or a pager's
cache and storage backend. You can supply an allocator and decide how values
are copied, borrowed and destroyed. [Choosing a container](docs/choosing.md)
compares the tradeoffs, including what happens if an allocation fails.

Error handling is part of that design. Ordinary operations use small status
codes; Results, error objects and diagnostics provide more detail when you need
it. Your application decides how to respond and how to present the information.

## Build and run

Use GNU Make 4.3 or later and a C compiler with the C math library.
The default flags target GCC in C89 mode. Unicode input data is bundled.

The full library targets machines with eight-bit bytes. On machines with
wider bytes, check the [byte and octet contracts](docs/contracts.md#native-bytes-and-octets)
for the modules you use. For instance, a byte in memory can hold 16 bits
while a file format still expects eight. The
[symbol sort example](examples/symbol_sort.c) shows how to order keys
containing zero and values above 255.

If you only need packed arrays, bitvectors or succinct trees,
[`make succinct`](docs/building.md#building-just-the-succinct-structures)
builds a smaller static library without the file formats.

If your target has no system heap, [`make embedded`](docs/building.md#building-without-a-system-heap)
builds a static subset with fixed buffers, allocator contexts, Results and
diagnostics. The [sensor example](examples/sensor_window.c) keeps a sliding
window of readings in four caller-owned slots. The
[signal monitor](examples/signal_bands.c) looks up thresholds in a Y-fast
trie backed by Swiss tables and sorted arrays, all in one arena.
The [fan controller](examples/versioned_limits.c) keeps two versions of
its settings in a 4 KiB arena on an eight-bit-byte target.

```sh
make -j4
make examples
./build/examples/getting_started
```

This produces `build/libdsa.a`, `build/libdsa.so` and the example executables.
See [building and installation](docs/building.md) for compiler options, installing
the library, pkg-config, CMake and Nix.

For a smaller program, `make MODULES="vec scan"` builds a static archive
and one header in `build/selected/`. [Module selection](docs/building.md#selecting-modules)
explains how to see exactly what gets linked into that archive.

## A first example

Create a vector, copy three integers into it, sort them and release its storage:

```c
#include <dsa.h>
#include <stdio.h>

static int compare_ints(const void *a, const void *b, void *user) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  (void)user;
  return (x > y) - (x < y);
}

int main(void) {
  int values[] = {3, 1, 2};
  ds_vec_t numbers;
  size_t i;

  if (DS_FAILED(ds_vec_init(&numbers, sizeof(int), NULL))) {
    return 1;
  }
  if (DS_FAILED(ds_vec_append(&numbers, values, 3))) {
    ds_vec_destroy(&numbers);
    return 1;
  }

  ds_vec_sort(&numbers, compare_ints, NULL);
  for (i = 0; i < ds_vec_size(&numbers); ++i) {
    printf("%d\n", *(const int *)ds_vec_at(&numbers, i));
  }

  ds_vec_destroy(&numbers);
  return 0;
}
```

This prints `1`, `2` and `3`, each on its own line. The vector owns its storage;
the original array remains yours. Passing `NULL` as the context selects the
default allocator. Supply a context to choose another allocator, or use
`ds_vec_init_buffer` for a fixed caller-owned buffer.

Save the example as `main.c` and compile it from the repository root:

```sh
cc -std=c89 -Iinclude main.c build/libdsa.a -lm -o demo
./demo
```

## Which header should I include?

Use `<dsa.h>` to explore the library, or include individual modules when you know
which APIs you need.

| Header | What it provides |
|---|---|
| `<dsa.h>` | All public modules |
| `<dsad.h>` | Data structures and shared services |
| `<dsaa.h>` | Algorithms and shared services |
| `<dsa/structures/vec.h>` | The vector API |
| `<dsa/algorithms/sort.h>` | Sorting algorithms |
| `<dsa/core/result.h>` | Results and their dependencies |

The compiler's include path points to `include/`, so the file
`include/dsa/structures/vec.h` is included as `<dsa/structures/vec.h>`.
Public headers live together under `include/`; their implementations live under
`src/` in matching groups. You do not need to include implementation files.

Each module header includes its dependencies. The umbrellas are conveniences;
all modules link to the same `libdsa` library and use the `ds_` function and type
prefix. Including an umbrella does not force every object in the static archive
into your executable.

## Handling errors

Suppose you add a pattern to an Aho–Corasick automaton. If the pattern
is already there, you still want its ID. If the allocator ran out of
space, you want to know that the original automaton is still useful.
The return value tells you which happened.

```c
int id;
ds_status_t st = ds_aho_corasick_add(ac, "red", 3, &id);
if (st == DS_OK || st == DS_EXISTS) {
  printf("Pattern ID %d\n", id);
} else {
  fprintf(stderr, "Could not add pattern (%s)\n", ds_status_name(st));
}
```

Other operations use the same small set of statuses.

| Status | Meaning |
|---|---|
| `DS_OK` | The operation completed normally |
| `DS_NOT_FOUND`, `DS_EMPTY`, `DS_EXISTS`, `DS_STOP` | A condition to handle according to the operation's contract |
| Negative `DS_ERR_*` values | A failure, such as allocation failure, invalid input or an I/O error |

`DS_FAILED(status)` checks for negative values. `DS_IS_OK(status)` checks
for exactly `DS_OK`. Use the module's contract to decide when you can
read the output. For example, `DS_SUCCEEDED(DS_NOT_FOUND)` is true even
though the lookup found no value.

When the caller needs more detail, it can also use errors, diagnostics
and Results.

- **Errors** identify a failure with a stable ID and can include a category,
  native error code and source location. Owned snapshots keep that information
  alive and can retain the error that caused it.
- **Diagnostics** carry named, typed details about an event. They can accompany
  success as well as failure. Modules can define their own IDs and field schemas
  without extending a central enum. Collectors can limit how many records they
  keep and report how many were dropped.
- **Results** hold either a success payload or an error payload, together with
  an ordered diagnostic log. `map` transforms a success; `and_then` chains the
  next operation. `map_error` and `or_else` work on the error branch. `zip`
  combines independently computed Results and their diagnostics.

Check the return status before reading a Result. For example, a lookup can
successfully build a Result that says a record is missing. In that case the
function returns `DS_OK` and `ds_result_is_err(&result)` is true. If allocating
the Result failed, the return status reports that failure and the destination
keeps its previous value.

Start with the returned status. If you also want a message, pass a context
initialized with `ds_context_init`. Read `ds_context_last_error(&ctx)`
right after the failure. It can still describe an earlier call, and a nested
call can replace it. The process default leaves error recording off.

A diagnostic sink returns `DS_OK` when it accepts a record. If a display
fills up halfway through a Result, `ds_result_drain_from` tells you where
to resume. The [worker example](examples/worker_reports.c) shows two imports
sharing one context, each with its own reports and progress.

Use stable IDs to identify errors. Choose the language when you display
them. You can [share a frozen catalog](docs/result-i18n.md#sharing-a-catalog)
with readers that use different locales.

See the [diagnostic guide](docs/diagnostics.md), [Results and localization](docs/result-i18n.md),
and the runnable [module diagnostics](examples/module_diagnostics.c)
and [error causes](examples/error_causes.c) examples.

## Memory and composition

Containers document whether they copy, borrow or own values. Intrusive
structures keep their links in your records. Contexts and copy/destroy callbacks
let you choose allocation and lifetime policies. Read [ownership](docs/ownership.md)
and [mutation and lifetimes](docs/container-lifetimes.md) before sharing values
or keeping pointers into a container across changes.

A custom allocator can start with just `alloc`, `free` and a user pointer.
Set the unused callbacks to `NULL` and describe its capabilities with
`ds_context_set_resource`. Containers can grow by copying live data into a
new block. With an arena, reserve early because each old block occupies
space until the arena is reset.

For your own allocations, `ds_context_try_alloc`, `ds_context_try_calloc`
and `ds_context_try_resize` distinguish a missing allocator, a size that
overflows and a request the allocator refused. They work with last-error
recording disabled. The [allocator example](examples/allocators.c) shows
how to use caller-owned memory.

Maps, ordered maps, priority queues, rank/select structures and storage backends
have interfaces that let you substitute implementations. Their
[component contracts](docs/contracts.md) explain the costs, allocation behavior
and cursor guarantees that come with each choice.

To process a sequence without building an intermediate container, use
[iterators](docs/composition.md). The [temperature example](examples/stream_totals.c)
filters missing readings and computes a mean in one pass. Built-in map,
filter and chain adapters use constant call-stack space at any depth. For a fixed
memory budget, the [packet example](examples/scan_workspace.c) asks for
the scratch size before it computes offsets.

Use [atomic batches](examples/route_update.c) when several graph edits
must succeed together. The [network example](examples/network_maintenance.c)
replaces two cables and computes the new minimum cost in one transaction.
For [priority queues](examples/meld_queues.c),
you can require a native meld to preserve handles or an atomic transfer
that can also copy across backends.

A [persistent vector](examples/owned_elements.c) can keep the previous
version of a list while you edit a new one. The versions share untouched
nodes. The [ownership guide](docs/ownership.md#persistent-versions) covers
when you need a clone, which handles you own and how to release them.
For branches, checkpoints, replay or retroactive edits, see the
[history layer](docs/history.md).

If a catalog grows larger than RAM, a [page-backed LSM tree](examples/paged_catalog.c)
can read, flush and compact it in blocks. To give another program a read-only
copy, [export the live keys](examples/snapshot_catalog.c) to an SSTable.
The export includes pending edits and leaves the source open for use after
the scan. The [storage guide](docs/contracts.md#streaming-sstables-and-lsm-trees)
explains what stays in memory and how to handle an interrupted write.

## Explore the repository

| Location | Contents |
|---|---|
| `include/dsa.h`, `include/dsad.h`, `include/dsaa.h` | Public umbrella headers |
| `include/dsa/core/` | Shared service APIs, including allocation and errors |
| `include/dsa/structures/` | Data structure APIs |
| `include/dsa/algorithms/` | Algorithm APIs |
| `src/` | Implementations, grouped like the public headers |
| `examples/` | Runnable programs demonstrating the APIs |
| `docs/` | Guides, contracts and module reference |
| `tools/`, `data/` | Unicode generator and its source data |
| `build/` | Generated files, libraries and executables |

Start with the [API guide](docs/api-overview.md), choose a program from the
[examples](examples/README.md), or browse the [documentation index](docs/README.md).
Public headers describe operations, preconditions and limits.

## License

[Do Whatever License](LICENSE). The [code of conduct](CODE_OF_CONDUCT) applies to
contributions. Bundled Unicode data carries the terms named in its file headers.
