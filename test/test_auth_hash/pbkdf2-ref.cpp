// Portable PBKDF2-HMAC-SHA256 for the native unit test only (FIPS 180-4, RFC 2104, RFC 8018).
// On the device auth-hash.cpp uses mbedTLS instead; this file provides authPbkdf2Sha256()
// for host builds, where mbedTLS is not available. Checked against RFC 7914 vectors in the test.
#include "auth-hash.h"
#include <string.h>

namespace
{
struct Sha256
{
    uint32_t h[8];
    uint8_t buf[64];
    uint64_t len;
    size_t n;
};

const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void block(Sha256 &s, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++)
    {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s.h[0], b = s.h[1], c = s.h[2], d = s.h[3], e = s.h[4], f = s.h[5], g = s.h[6], h = s.h[7];
    for (int i = 0; i < 64; i++)
    {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    s.h[0] += a, s.h[1] += b, s.h[2] += c, s.h[3] += d, s.h[4] += e, s.h[5] += f, s.h[6] += g, s.h[7] += h;
}

void init(Sha256 &s)
{
    const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s.h, iv, sizeof(iv));
    s.len = 0;
    s.n = 0;
}

void update(Sha256 &s, const uint8_t *p, size_t len)
{
    s.len += len;
    while (len--)
    {
        s.buf[s.n++] = *p++;
        if (s.n == 64)
        {
            block(s, s.buf);
            s.n = 0;
        }
    }
}

void finish(Sha256 &s, uint8_t out[32])
{
    uint64_t bits = s.len * 8;
    uint8_t pad = 0x80, zero = 0;
    update(s, &pad, 1);
    while (s.n != 56)
        update(s, &zero, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++)
        l[i] = bits >> (56 - 8 * i);
    update(s, l, 8);
    for (int i = 0; i < 8; i++)
        out[4 * i] = s.h[i] >> 24, out[4 * i + 1] = s.h[i] >> 16, out[4 * i + 2] = s.h[i] >> 8, out[4 * i + 3] = s.h[i];
}

void hmac(const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen, uint8_t out[32])
{
    uint8_t k[64] = {0}, pad[64];
    Sha256 s;
    if (keyLen > 64)
    {
        init(s);
        update(s, key, keyLen);
        finish(s, k);
    }
    else
        memcpy(k, key, keyLen);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    uint8_t inner[32];
    init(s);
    update(s, pad, 64);
    update(s, msg, msgLen);
    finish(s, inner);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    init(s);
    update(s, pad, 64);
    update(s, inner, 32);
    finish(s, out);
}
} // namespace

bool authPbkdf2Sha256(const uint8_t *password, size_t passwordLen, const uint8_t *salt, size_t saltLen,
                      uint32_t iterations, uint8_t *out, size_t outLen)
{
    uint8_t msg[AUTH_SALT_MAX + 4], u[32], t[32];
    if (saltLen > AUTH_SALT_MAX || iterations == 0)
        return false;
    memcpy(msg, salt, saltLen);
    for (uint32_t blockNo = 1; outLen; blockNo++)
    {
        msg[saltLen] = blockNo >> 24, msg[saltLen + 1] = blockNo >> 16, msg[saltLen + 2] = blockNo >> 8, msg[saltLen + 3] = blockNo;
        hmac(password, passwordLen, msg, saltLen + 4, u);
        memcpy(t, u, 32);
        for (uint32_t i = 1; i < iterations; i++)
        {
            hmac(password, passwordLen, u, 32, u);
            for (int j = 0; j < 32; j++)
                t[j] ^= u[j];
        }
        size_t n = outLen < 32 ? outLen : 32;
        memcpy(out, t, n);
        out += n;
        outLen -= n;
    }
    return true;
}
