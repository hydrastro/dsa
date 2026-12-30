#ifndef DSA_CORE_VERSION_H
#define DSA_CORE_VERSION_H

/* Source version and shared-library ABI are independent. Compare the ABI
 * with ds_abi_version() before exchanging public structs across a boundary. */
#define DSA_VERSION_STRING "0.0.0"
#define DSA_ABI_VERSION 3

#ifdef __cplusplus
extern "C" {
#endif

const char *ds_version_string(void);
unsigned int ds_abi_version(void);

#ifdef __cplusplus
}
#endif

#endif
