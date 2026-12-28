/* A frame arrives in two pieces. Each element carries one wire octet,
 * even when a native C byte has more than eight bits. */
#include <dsa/algorithms/hash.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
  const unsigned char header[] = {0x01, 0x00, 0x04};
  const unsigned char payload[] = {0xA0, 0x00, 0xFF, 0x23};
  unsigned long crc;
  ds_status_t status;

  status = ds_crc32c_octets(0, header, sizeof header, &crc);
  if (status == DS_OK) {
    status = ds_crc32c_octets(crc, payload, sizeof payload, &crc);
  }
  if (status != DS_OK) {
    fputs("Invalid frame octets\n", stderr);
    return EXIT_FAILURE;
  }
  printf("Frame CRC-32C = %08lX\n", crc);
  return EXIT_SUCCESS;
}
