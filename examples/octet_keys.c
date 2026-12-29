/* Fingerprint a packet and find its first record marker.
 * The sender defines each element as an octet, including the zeroes. */
#include <dsa/algorithms/hash.h>
#include <dsa/algorithms/string_search.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct marker {
  size_t kind;
  size_t offset;
} marker_t;

static bool first_marker(size_t kind, size_t offset, void *user) {
  marker_t *found = (marker_t *)user;
  found->kind = kind;
  found->offset = offset;
  return false;
}

int main(void) {
  static const unsigned char sample[] = {0xFF, 0x00, 0x01};
  static const unsigned char alarm[] = {0xFF, 0x00, 0x02};
  static const unsigned char *const markers[] = {sample, alarm};
  static const size_t lengths[] = {sizeof sample, sizeof alarm};
  static const unsigned char packet[] = {0x10, 0xFF, 0x00, 0x02, 0x4A};
  marker_t found;
  unsigned long fingerprint;
  ds_status_t status;

  status = ds_hash_xxh32_octets(packet, sizeof packet, 0, &fingerprint);
  if (status != DS_OK) {
    fprintf(stderr, "Invalid packet (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }

  status = ds_commentz_walter_search_ex(packet, sizeof packet, markers,
                                        lengths, 2, first_marker, &found,
                                        NULL, NULL);
  if (status == DS_STOP) {
    printf("Packet %08lX contains an %s record at offset %lu\n", fingerprint,
           found.kind == 0 ? "ordinary" : "alarm", (unsigned long)found.offset);
  } else if (status == DS_OK) {
    puts("No record marker found");
  } else {
    fprintf(stderr, "Search failed (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
