// SHA-256 (FIPS 180-4): the downloaded model parts and update packages are checked against the manifest's sums.
#ifndef CHAT_SHA256_H
#define CHAT_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t fill;
} Sha256;

void sha256_init(Sha256* s);
void sha256_update(Sha256* s, const void* data, size_t n);
void sha256_final(Sha256* s, uint8_t out[32]);
void sha256_hex(const uint8_t d[32], char out[65]);
// The sum of bytes [off, off + n) of a file as 64 hex digits; progress (may be NULL) gets the bytes done now and then
// and stops the work with a nonzero return. Returns 0, 1 if stopped, or -1 if the file cannot be read.
int sha256_file(const char* path, uint64_t off, uint64_t n, char out[65], int (*progress)(void*, uint64_t, uint64_t),
                void* user);

#endif
