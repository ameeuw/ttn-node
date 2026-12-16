#include "auth-hash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

bool authPbkdf2Sha256(const uint8_t *password, size_t passwordLen, const uint8_t *salt, size_t saltLen,
                      uint32_t iterations, uint8_t *out, size_t outLen)
{
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, password, passwordLen, salt, saltLen,
                                         iterations, outLen, out) == 0;
}
#endif

static const char PREFIX[] = "pbkdf2-sha256$";

bool authEqual(const void *a, const void *b, size_t len)
{
    const volatile uint8_t *x = (const volatile uint8_t *)a, *y = (const volatile uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++)
        diff |= x[i] ^ y[i];
    return diff == 0;
}

static void toHex(const uint8_t *b, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++)
    {
        out[2 * i] = digits[b[i] >> 4];
        out[2 * i + 1] = digits[b[i] & 15];
    }
    out[2 * n] = 0;
}

static int hexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// Decode exactly `len` hex chars at `in` into `out` (len / 2 bytes).
static bool fromHex(const char *in, size_t len, uint8_t *out)
{
    if (len % 2)
        return false;
    for (size_t i = 0; i < len; i += 2)
    {
        int hi = hexDigit(in[i]), lo = hexDigit(in[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i / 2] = hi << 4 | lo;
    }
    return true;
}

struct HashRecord
{
    uint32_t iterations;
    uint8_t salt[AUTH_SALT_MAX];
    size_t saltLen;
    uint8_t hash[AUTH_HASH_LEN];
};

static bool parseRecord(const char *record, HashRecord &r)
{
    if (!record || strncmp(record, PREFIX, sizeof(PREFIX) - 1) != 0)
        return false;
    const char *p = record + sizeof(PREFIX) - 1;
    if (*p < '1' || *p > '9')
        return false;
    char *end;
    unsigned long iterations = strtoul(p, &end, 10);
    if (*end != '$' || iterations > AUTH_ITERATIONS_MAX)
        return false;
    r.iterations = iterations;

    const char *salt = end + 1, *sep = strchr(salt, '$');
    if (!sep)
        return false;
    size_t saltHex = sep - salt;
    if (saltHex < 2 * AUTH_SALT_MIN || saltHex > 2 * AUTH_SALT_MAX || !fromHex(salt, saltHex, r.salt))
        return false;
    r.saltLen = saltHex / 2;

    const char *hash = sep + 1;
    return strlen(hash) == 2 * AUTH_HASH_LEN && fromHex(hash, 2 * AUTH_HASH_LEN, r.hash);
}

bool authHashCreate(const char *password, const uint8_t *salt, size_t saltLen, uint32_t iterations,
                    char *record, size_t recordSize)
{
    uint8_t hash[AUTH_HASH_LEN];
    if (!password || saltLen < AUTH_SALT_MIN || saltLen > AUTH_SALT_MAX || iterations == 0 || iterations > AUTH_ITERATIONS_MAX)
        return false;
    // prefix + 10 digits + '$' + salt + '$' + hash + terminator
    if (recordSize < sizeof(PREFIX) + 10 + 2 + 2 * saltLen + 2 * AUTH_HASH_LEN)
        return false;
    if (!authPbkdf2Sha256((const uint8_t *)password, strlen(password), salt, saltLen, iterations, hash, sizeof(hash)))
        return false;
    char saltHex[2 * AUTH_SALT_MAX + 1], hashHex[2 * AUTH_HASH_LEN + 1];
    toHex(salt, saltLen, saltHex);
    toHex(hash, sizeof(hash), hashHex);
    snprintf(record, recordSize, "%s%lu$%s$%s", PREFIX, (unsigned long)iterations, saltHex, hashHex);
    memset(hash, 0, sizeof(hash));
    return true;
}

bool authHashValid(const char *record)
{
    HashRecord r;
    return parseRecord(record, r);
}

bool authHashVerify(const char *password, const char *record)
{
    HashRecord r;
    uint8_t hash[AUTH_HASH_LEN];
    if (!password || !parseRecord(record, r))
        return false;
    if (!authPbkdf2Sha256((const uint8_t *)password, strlen(password), r.salt, r.saltLen, r.iterations, hash, sizeof(hash)))
        return false;
    bool ok = authEqual(hash, r.hash, sizeof(hash));
    memset(hash, 0, sizeof(hash));
    return ok;
}
