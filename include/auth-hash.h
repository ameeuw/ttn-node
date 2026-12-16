#ifndef AUTH_HASH_H_
#define AUTH_HASH_H_

// Password hashing for the web UI/API and MQTT login: PBKDF2-HMAC-SHA256 with a random
// per-password salt. Only this record is stored (NVS "config"/"auth_hash"), never the password:
//
//   pbkdf2-sha256$<iterations>$<salt hex>$<32-byte hash hex>
//
// The iteration count is part of the record, so it can change without invalidating old hashes.
// No Arduino dependencies: test/test_auth_hash runs this on the host (pio test -e native).

#include <stddef.h>
#include <stdint.h>

#define AUTH_SALT_LEN 16    // bytes, new hashes
#define AUTH_SALT_MIN 8     // bytes, accepted in records
#define AUTH_SALT_MAX 32
#define AUTH_HASH_LEN 32    // bytes (SHA-256)
#define AUTH_ITERATIONS_MAX 10000000UL
#define AUTH_RECORD_MAX 160 // chars incl. terminator

// PBKDF2-HMAC-SHA256. Device: mbedTLS (auth-hash.cpp); host test: test/test_auth_hash/pbkdf2-ref.cpp.
bool authPbkdf2Sha256(const uint8_t *password, size_t passwordLen, const uint8_t *salt, size_t saltLen,
                      uint32_t iterations, uint8_t *out, size_t outLen);

// Hash `password` into `record` (see above). False if the buffer is too small or PBKDF2 fails.
bool authHashCreate(const char *password, const uint8_t *salt, size_t saltLen, uint32_t iterations,
                    char *record, size_t recordSize);
// True if `password` matches `record`. Takes as long as one PBKDF2 run; constant-time compare.
bool authHashVerify(const char *password, const char *record);
// True if `record` is a well-formed hash record.
bool authHashValid(const char *record);
// Constant-time comparison of two buffers (no early exit on the first difference).
bool authEqual(const void *a, const void *b, size_t len);

#endif
