// Stand-in for the OpenSSL hashing calls Cemu's renderer uses (botw-recomp, MIT).
// Compact SHA-1 / SHA-256; avoids an OpenSSL dependency on Windows.
#pragma once
#include <cstddef>
#include <cstdint>
#define SHA_DIGEST_LENGTH 20
#define SHA256_DIGEST_LENGTH 32
unsigned char* SHA256(const unsigned char* data, size_t len, unsigned char* md);
unsigned char* SHA1(const unsigned char* data, size_t len, unsigned char* md);
