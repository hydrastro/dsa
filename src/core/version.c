#include <dsa/core/version.h>

int ds_abi_matches(const ds_abi_layout_t *caller) {
  static const ds_abi_layout_t lib = DSA_ABI_LAYOUT_INIT;
  return caller != NULL && caller->abi == lib.abi &&
         caller->byte_bits == lib.byte_bits &&
         caller->uchar_bool == lib.uchar_bool &&
         caller->bool_size == lib.bool_size &&
         caller->int_size == lib.int_size &&
         caller->long_size == lib.long_size &&
         caller->size_size == lib.size_size &&
         caller->pointer_size == lib.pointer_size &&
         caller->double_size == lib.double_size &&
         caller->long_double_size == lib.long_double_size &&
         caller->status_size == lib.status_size &&
         caller->alignment == lib.alignment &&
         caller->context_size == lib.context_size &&
         caller->reporter_offset == lib.reporter_offset &&
         caller->arena_size == lib.arena_size &&
         caller->pool_size == lib.pool_size &&
         caller->iterator_size == lib.iterator_size;
}

unsigned int ds_build_features(void) {
  unsigned int flags = 0;
#ifndef DS_NO_DEFAULT_HEAP
  flags |= DSA_BUILD_DEFAULT_HEAP;
#endif
#if DSA_BOOL_IS_UCHAR
  flags |= DSA_BUILD_UCHAR_BOOL;
#endif
#if CHAR_BIT == 8
  flags |= DSA_BUILD_NATIVE_OCTETS;
#endif
  return flags;
}

const char *ds_version_string(void) { return DSA_VERSION_STRING; }

unsigned int ds_abi_version(void) { return DSA_ABI_VERSION; }
