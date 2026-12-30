# Building and embedding

The full build needs a C compiler, GNU Make 4.3 or later and the C math library. The default
warning flags target GCC. The library, examples and Unicode generator compile
in C89 mode.
The full library uses bounded formatting (`snprintf` and `vsnprintf`),
a way to copy a `va_list`, and POSIX system calls in the POSIX page store.
These facilities go beyond the ISO C89 runtime. If you have no system
heap or file services, see [the embedded build](#building-without-a-system-heap).
Unicode 17.0.0 input data is bundled, so building needs no download.

```sh
make -j4
make examples
./build/examples/getting_started
```

`make` produces `build/libdsa.a` and `build/libdsa.so`. Objects, dependency files,
generated Unicode tables and example executables all live under `build/`.
`make clean` removes that directory. You can choose a separate output directory
with `BUILD_DIR=build/debug`; use the same setting for each command in that build.

## Boolean support in C89

GCC and Clang provide `<stdbool.h>` even in C89 mode. For a C toolchain
without that header, use the same setting for the library and every C
file that includes its headers.

```sh
make CPPFLAGS=-DDS_NO_STDBOOL embedded
cc -std=c89 -DDS_NO_STDBOOL -Iinclude -c device.c
```

This setting defines `bool` as `unsigned char` and supplies `true` and
`false`. Use these two values or the result of a comparison for Boolean
arguments, fields and callback returns. Assigning an arbitrary integer
to an unsigned character can truncate it. In this mode, keep other
definitions of `bool` out of the translation unit. Use the standard
configuration for C++ and C23 applications. The installed `dsa.pc`
for the full library carries the flag when supplied in `CPPFLAGS`.

## Source and binary versions

`<dsa/core/version.h>` defines `DSA_VERSION_STRING` and `DSA_ABI_VERSION`.
The corresponding library functions are `ds_version_string()` and
`ds_abi_version()`. The source version also appears in `pkg-config --modversion dsa`.
A program loading a library dynamically can compare the ABI value with its
compiled header before passing any structs across the boundary.

The ELF build installs `libdsa.so` as a relative link to
`libdsa.so.<ABI>`. The dynamic loader looks up that ABI-specific filename.
Keep both files together. For a linker with a different spelling of the
shared library name option, override `SONAME_FLAGS`. Include the ABI number
in that name. Recompile all consumers when changing public struct layouts.

## Byte width and checksums

The full library targets eight-bit bytes. On a wider machine, select modules
whose [native byte and octet rules](contracts.md#native-bytes-and-octets)
fit your target. The memory allocator counts C bytes. For a protocol field
such as a packet identifier, supply one value in 0 through 255 per element
to the checked octet functions. See [the packet example](../examples/octet_keys.c).

The CRC-32C implementation can also be compiled on its own. For a small
target, this builds a table-free version without CPU dispatch.

```sh
cc -std=c89 -pedantic-errors -Os -DDS_CRC32C_SMALL -Iinclude \
  src/algorithms/crc32c.c examples/frame_checksum.c -o frame_checksum
```

With eight-bit bytes the default build uses slicing by eight and can use
SSE4.2 at runtime on supported x86-64 compilers with a 64-bit unsigned
long. `DS_CRC32C_PORTABLE` disables the instruction path but keeps the
tables. For the distinct IEEE CRC-32 in `hash.c`, define `DS_CRC32_SMALL`
to omit its lookup table. Both CRCs use bitwise updates on wider machines.
Keep these flags in `CPPFLAGS` for every invocation of Make.

## Building without a system heap

`make embedded` produces `build/libdsa-embedded.a`. The
[embedded header](../include/dsa_embedded.h) lists the available modules.
They include the succinct structures, vectors, ring buffers, queues,
Aho-Corasick, integer arithmetic, checksums, Results and diagnostics.
The archive also contains the seven hash-map backends, the four ordered
backends, X-fast and Y-fast tries, and invertible Bloom lookup tables.
You can also use the persistent vectors, HAMT, red-black tree, trie, finger
tree and the priority queue interface with all 17 built-in backends.
The timing wheel uses intrusive timers and fixed storage. Scans and PRAM
operations use the same executor interface as the hosted library. Supply
a context with storage for algorithms that need temporary arrays.
Use this archive on its own. The objects in `build/embedded/obj` have their
own compiler settings, so you can also build the full library in the same
source tree.

To try the embedded library on a development machine, run

```sh
make -j4 embedded-examples
./build/embedded/sensor_window
./build/embedded/sparse_wavelet
./build/embedded/signal_bands
./build/embedded/meld_queues
./build/embedded/persistent_trie
./build/embedded/versioned_limits
```

The [sensor window](../examples/sensor_window.c) uses a fixed array.
The [device index](../examples/sparse_wavelet.c) builds a wavelet tree
in a caller-supplied arena. The [signal monitor](../examples/signal_bands.c)
uses the same allocation policy with Swiss prefix tables and sorted
Y-fast buckets. The [queue example](../examples/meld_queues.c) uses
one arena for both queues. The [trie](../examples/persistent_trie.c) and
[red-black tree](../examples/versioned_limits.c) examples keep a previous
version alive while editing the next one.

The demonstration programs use stdio to print their output. The archive
itself has no dependency on stdio, the system heap, the math library,
Unicode generation or POSIX services.

The build defines `DS_NO_DEFAULT_HEAP`. Fresh contexts and the default
context have no allocation callbacks. Use a fixed-buffer initializer or
bind storage before constructing objects that allocate.

```c
unsigned char storage[4096];
ds_arena_t arena;
ds_context_t context;

ds_context_init(&context);
ds_arena_init(&arena, storage, sizeof storage);
ds_context_use_arena(&context, &arena);
```

Pass `&context` to constructors and keep the context, arena and storage
alive until all those objects have been released. An attempt to allocate
through a missing callback returns NULL and records `DS_ERR_UNSUPPORTED`
in the context. A constructor that receives NULL may report
`DS_ERR_ALLOC`. Plain error and diagnostic formatting needs only a
caller-provided character buffer.

For a cross-build, set `CC` and `AR` to the target tools. For example,
with an ARM GCC toolchain installed, use

```sh
make BUILD_DIR=build/device CC=arm-none-eabi-gcc AR=arm-none-eabi-ar embedded
```

The GCC defaults use C89 mode with `-Os -ffreestanding`, portable bit
operations and table-free CRCs. The target needs `<stddef.h>`, `<limits.h>`
and declarations for the string routines in `<string.h>`. The
[Boolean configuration](#boolean-support-in-c89) covers toolchains
without `<stdbool.h>`. To link every module, provide `memcmp`, `memcpy`,
`memmove`, `memset`, `strcmp` and `strlen`, plus any arithmetic helpers
the target compiler requires. The build places functions and data in
individual sections. With GNU ld, link the application with
`-Wl,--gc-sections` to discard unused code and data.

Alignment and pointer ownership checks assume flat, linearly addressed
memory. The address must be representable by the unsigned integer type
used in `src/core/checked.c`. On a target with a different address width,
you can specify that type with `DS_ADDRESS_TYPE`. See the
[allocator contracts](contracts.md#resources) for details.
Check stack and arena capacity on the actual device. A fixed allocator
limits heap use but does not bound the stack of every algorithm.

## Building just the succinct structures

Use `make succinct` to build `build/libdsa-succinct.a`. It includes bitsets,
bitvectors, packed arrays, rank/select, Elias–Fano, wavelet trees and
matrices, and the LOUDS, balanced parentheses and DFUDS tree encodings.
It also includes their core dependencies, bit operations and CRC-32C.
The build skips the Unicode generator, file formats and shared library.

For example, try the [device lookup](../examples/sparse_wavelet.c) with
portable bit operations and a table-free checksum.

```sh
make -j4 BUILD_DIR=build/small CPPFLAGS="-DDS_BITS_PORTABLE -DDS_CRC32C_SMALL" succinct-examples
./build/small/succinct/sparse_wavelet
```

Include the individual module headers and link against this archive alone.
The same runtime requirements for the core still apply. The default
allocator uses the C heap. The example supplies an arena for both the
index and its construction buffers.

The structures pack bits by the value width of `unsigned long`. A buffer
size still counts native C bytes. For example, on a machine with 16-bit
bytes and a 32-bit unsigned long without padding, a word occupies two
bytes and carries 32 bits. Check the build on your target before relying
on it for a particular compiler or ABI.

## Include only what you need

| Header | Includes |
|---|---|
| `<dsa.h>` | All public modules |
| `<dsa_embedded.h>` | Modules available in the embedded archive |
| `<dsad.h>` | Data structures and shared services |
| `<dsaa.h>` | Algorithms and shared services |
| `<dsa/structures/vec.h>` | One container and its dependencies |
| `<dsa/algorithms/sort.h>` | One algorithm family and its dependencies |
| `<dsa/core/result.h>` | One shared service and its dependencies |

The umbrellas are conveniences. They do not change allocation, dispatch or
linkage. Each module includes its own dependencies; an algorithm may naturally
depend on a structure. The full library also supplies all the modules in
the embedded header. The C function and type prefix is `ds_`.

From a source checkout:

```sh
cc -std=c89 -Iinclude examples/getting_started.c build/libdsa.a -lm -o getting_started
./getting_started
```

This links the archive explicitly. A static linker pulls in the object files
needed by your program; including an umbrella does not force the whole archive
into the executable.

## Install

```sh
make install PREFIX="$HOME/.local"
```

Headers go under `PREFIX/include`, libraries under `PREFIX/lib`, and `dsa.pc`
under `PREFIX/lib/pkgconfig`. `DESTDIR` stages an installation for packaging.
`INCLUDEDIR`, `LIBDIR` and `PKGCONFIGDIR` can also be set individually.

With that pkg-config directory on `PKG_CONFIG_PATH`:

```sh
cc -std=c89 $(pkg-config --cflags dsa) my_program.c \
  $(pkg-config --libs dsa) -o my_program
```

For static linking, use the installed `libdsa.a` explicitly and add `-lm`, or use
`pkg-config --static --libs dsa` with your compiler's static-link options.
`pkg-config --static` supplies private dependencies; it does not select the
archive by itself. A shared build also needs the installation's library directory
on the runtime loader's search path.

`make uninstall PREFIX=...` removes the files installed by this layout. Use the
same path settings and `DESTDIR` as for installation.

## Build options

`CC`, `AR`, `CPPFLAGS`, `CFLAGS`, `LDFLAGS`, `LDLIBS`, `EXAMPLE_CFLAGS` and
`GEN_CFLAGS` are configurable. `HOSTCC` defaults to `CC` and builds the
Unicode generator with `GEN_CFLAGS`. To cross-compile the full static library,
use `make static` with `HOSTCC` set to a compiler for the build machine.
For the embedded archive, use `EMBEDDED_CFLAGS` and `EMBEDDED_CPPFLAGS`
to override its compile flags and bit-operation defaults.
The robust-predicate module always adds `-ffp-contract=off`; its error bounds
require separate floating-point operations. Do not enable fast-math for it.

```sh
make BUILD_DIR=build/debug CFLAGS='-std=c89 -Wall -Wextra -O0 -g -fPIC'
```

Make records build settings in `$(BUILD_DIR)/.flags`. Changing compiler,
archiver or linker flags updates the targets that depend on them. Keep
different `BUILD_DIR` values for configurations you want to retain at
the same time. Rebuild from a clean directory when replacing a toolchain
at the same path or changing environment settings outside Make.

The optional development targets compile every installed header on its own
(`check-headers`), compile all library sources at `-O0` or `-O3`
(`check-noinline`, `check-o3`), format handwritten sources (`format`,
`format-check`, using clang-format), and run static analysis (`lint`, using
cppcheck). These tools are not needed to build or use the library.

The Nix flake provides `nix build` and `nix develop` on x86-64 Linux.
