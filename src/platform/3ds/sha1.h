// SHA-1 (FIPS 180-4), for recognising ROMs by their checksum.
#ifndef SMW_SHA1_H_
#define SMW_SHA1_H_

#include <stddef.h>
#include <stdint.h>

typedef struct Sha1 {
  uint32_t h[5];
  uint64_t length;    // bytes so far
  uint8_t block[64];
  size_t used;        // bytes in block
} Sha1;

void Sha1_Init(Sha1 *s);
void Sha1_Update(Sha1 *s, const void *data, size_t size);
void Sha1_Final(Sha1 *s, uint8_t digest[20]);
void Sha1_Digest(const void *data, size_t size, uint8_t digest[20]);
// 40 lowercase hex digits and a NUL.
void Sha1_ToHex(const uint8_t digest[20], char hex[41]);

#endif  // SMW_SHA1_H_
