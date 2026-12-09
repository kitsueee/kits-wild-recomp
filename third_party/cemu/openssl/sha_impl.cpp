// SHA-1 and SHA-256 (botw-recomp, MIT). Straightforward implementations of FIPS 180-4.
#include "openssl/evp.h"
#include <cstring>
#include <vector>

namespace {
inline uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

struct Sha1 {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    uint64_t len = 0; uint8_t buf[64]; size_t n = 0;
    void block(const uint8_t* p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = uint32_t(p[4*i]) << 24 | uint32_t(p[4*i+1]) << 16 | uint32_t(p[4*i+2]) << 8 | p[4*i+3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    void update(const uint8_t* p, size_t l) {
        len += l;
        while (l) { size_t c = std::min(l, 64 - n); memcpy(buf + n, p, c); n += c; p += c; l -= c; if (n == 64) { block(buf); n = 0; } }
    }
    void final(uint8_t* out) {
        uint64_t bits = len * 8; uint8_t pad = 0x80; update(&pad, 1);
        uint8_t z = 0; while (n != 56) update(&z, 1);
        uint8_t l8[8]; for (int i = 0; i < 8; i++) l8[i] = uint8_t(bits >> (56 - 8 * i)); update(l8, 8);
        for (int i = 0; i < 5; i++) for (int j = 0; j < 4; j++) out[4*i+j] = uint8_t(h[i] >> (24 - 8 * j));
    }
};

struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint64_t len = 0; uint8_t buf[64]; size_t n = 0;
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
            0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
            0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
            0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = uint32_t(p[4*i]) << 24 | uint32_t(p[4*i+1]) << 16 | uint32_t(p[4*i+2]) << 8 | p[4*i+3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ror(w[i-15], 7) ^ ror(w[i-15], 18) ^ (w[i-15] >> 3), s1 = ror(w[i-2], 17) ^ ror(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const uint8_t* p, size_t l) {
        len += l;
        while (l) { size_t c = std::min(l, 64 - n); memcpy(buf + n, p, c); n += c; p += c; l -= c; if (n == 64) { block(buf); n = 0; } }
    }
    void final(uint8_t* out) {
        uint64_t bits = len * 8; uint8_t pad = 0x80; update(&pad, 1);
        uint8_t z = 0; while (n != 56) update(&z, 1);
        uint8_t l8[8]; for (int i = 0; i < 8; i++) l8[i] = uint8_t(bits >> (56 - 8 * i)); update(l8, 8);
        for (int i = 0; i < 8; i++) for (int j = 0; j < 4; j++) out[4*i+j] = uint8_t(h[i] >> (24 - 8 * j));
    }
};
} // namespace

struct EVP_MD_CTX { Sha1 s; };
unsigned char* SHA256(const unsigned char* d, size_t l, unsigned char* md) { Sha256 s; s.update(d, l); s.final(md); return md; }
unsigned char* SHA1(const unsigned char* d, size_t l, unsigned char* md) { Sha1 s; s.update(d, l); s.final(md); return md; }
EVP_MD_CTX* EVP_MD_CTX_new() { return new EVP_MD_CTX(); }
void EVP_MD_CTX_free(EVP_MD_CTX* c) { delete c; }
const EVP_MD* EVP_sha1() { static EVP_MD m{1}; return &m; }
int EVP_DigestInit(EVP_MD_CTX* c, const EVP_MD*) { c->s = Sha1(); return 1; }
int EVP_DigestUpdate(EVP_MD_CTX* c, const void* d, size_t n) { c->s.update((const uint8_t*)d, n); return 1; }
int EVP_DigestFinal_ex(EVP_MD_CTX* c, unsigned char* md, unsigned int* s) { c->s.final(md); if (s) *s = 20; return 1; }
