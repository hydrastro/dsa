# Compatibility at a library boundary

[version.h](../include/dsa/core/version.h) defines the source version and
the shared-library ABI number. Use the source version when identifying a
package. Use the ABI number when deciding which shared object to load.
A source version alone does not identify a build. Record the revision,
module selection and compiler options when distributing a binary.

## Before passing an object across the boundary

Compile the following check in the application, using the same options as
the translation units that call DSA.

```c
#include <dsa/core/version.h>
#include <stdlib.h>

int main(void) {
  static const ds_abi_layout_t here = DSA_ABI_LAYOUT_INIT;
  if (ds_abi_version() != DSA_ABI_VERSION || !ds_abi_matches(&here)) {
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
```

The layout check compares the ABI number, `CHAR_BIT`, the boolean
representation, scalar and status sizes, alignment, context size and the
offset of its reporter. The check returns an `int` so it can diagnose a
boolean mismatch. An application and library must already agree on the
target architecture, basic C calling convention and how to pass a pointer.
The check samples representative layouts. It cannot certify every public
struct, callback signature or compiler option.

`ds_build_features()` reports the library's compile-time settings. Inspect
`DSA_BUILD_DEFAULT_HEAP` before relying on an ordinary context to provide
allocation callbacks. `DSA_BUILD_UCHAR_BOOL` identifies the C89 unsigned
character fallback. `DSA_BUILD_NATIVE_OCTETS` indicates eight bits per C
byte. These flags describe the build, independent of any particular
allocator or data source.

## What must agree

| Boundary | Contract |
|---|---|
| Application and library | Use headers and objects from the same ABI and the same boolean mode. Rebuild consumers after a public layout or callback signature change. |
| Custom backend | Initialize every required operation and advertise only guarantees the implementation provides. Preserve the documented meanings of statuses and output parameters. |
| Owning handles | Use the library's retain, clone, release and destroy operations. Owning structs can contain internal references. Copying their bytes can duplicate ownership. |
| Status and domain errors | Branch on the documented status. Compare a stable error ID by content with `ds_error_matches`. Message wording and localized text are presentation details. |
| Persistent data | Use the format's version, byte encoding, comparator ID and hash rules. Keep the same meaning for a saved identifier across processes. |

Public struct layout, operation-table entries, enum values crossing the API
and exported function signatures are part of the ABI. Adding an independent
function can be binary compatible, but a consumer that calls it must link to
a library providing it. A selected archive exposes only its selected
implementations and their dependencies. Use [the module list](building.md#selecting-modules)
when packaging a subset.

## Bytes on disk

Widths returned by `sizeof` and counts passed to allocation callbacks are
in native C bytes. For an octet format, pass each encoded value through
the format's checked interface. A wider `unsigned char` may hold a value
above 255. See [native bytes and octets](contracts.md#native-bytes-and-octets).

Store keys, values and explicitly encoded metadata. Keep raw pointers,
cursor coordinates, padding and allocator state out of persistent formats.
An ABI match alone says nothing about whether an SSTable was built with
the same ordering or whether an image uses a supported format.
