# Building and embedding

You need a C compiler, GNU Make 4.3 or later, and the C math library. The default
warning flags target GCC. The library, examples and Unicode generator compile
in C89 mode.
The supported toolchain still needs `<stdbool.h>`, a safe `va_list` copy
facility, and bounded formatting functions such as `snprintf`. C89 compiler
mode does not mean the library requires only ISO C89 runtime facilities.
POSIX file helpers use POSIX system calls; their headers document platform
behavior. Unicode 17.0.0 input data is bundled, so building needs no download.

```sh
make -j4
make examples
./build/examples/getting_started
```

`make` produces `build/libdsa.a` and `build/libdsa.so`. Objects, dependency files,
generated Unicode tables and example executables all live under `build/`.
`make clean` removes that directory. You can choose a separate output directory
with `BUILD_DIR=build/debug`; use the same setting for each command in that build.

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
Use a fresh `BUILD_DIR` when changing these compiler flags.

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
| `<dsad.h>` | Data structures and shared services |
| `<dsaa.h>` | Algorithms and shared services |
| `<dsa/structures/vec.h>` | One container and its dependencies |
| `<dsa/algorithms/sort.h>` | One algorithm family and its dependencies |
| `<dsa/core/result.h>` | One shared service and its dependencies |

The umbrellas are conveniences. They do not change allocation, dispatch or
linkage. Each module includes its own dependencies; an algorithm may naturally
depend on a structure. All three umbrellas link to the same library. The C
function and type prefix is `ds_`.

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
`GEN_CFLAGS` are configurable. `GEN_CFLAGS` controls the Unicode generator.
The robust-predicate module always adds `-ffp-contract=off`; its error bounds
require separate floating-point operations. Do not enable fast-math for it.

```sh
make BUILD_DIR=build/debug CFLAGS='-std=c89 -Wall -Wextra -O0 -g -fPIC'
```

Use a fresh output directory when changing compiler flags, since Make does not
track command-line variable changes as file dependencies.

The optional development targets compile every installed header on its own
(`check-headers`), compile all library sources at `-O0` or `-O3`
(`check-noinline`, `check-o3`), format handwritten sources (`format`,
`format-check`, using clang-format), and run static analysis (`lint`, using
cppcheck). These tools are not needed to build or use the library.

The Nix flake provides `nix build` and `nix develop` on x86-64 Linux.
