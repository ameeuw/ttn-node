// Native unit test for the password hash (src/auth-hash.cpp): pio test -e native
#include <unity.h>
#include <stdio.h>
#include <string.h>
#include "auth-hash.h"

void setUp() {}
void tearDown() {}

static void toHex(const uint8_t *b, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++)
        sprintf(out + 2 * i, "%02x", b[i]);
}

// RFC 7914 section 11: PBKDF2-HMAC-SHA256 test vectors (checks the host PBKDF2 backend).
static void test_pbkdf2_rfc7914()
{
    uint8_t out[64];
    char hex[129];
    TEST_ASSERT_TRUE(authPbkdf2Sha256((const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 1, out, 64));
    toHex(out, 64, hex);
    TEST_ASSERT_EQUAL_STRING("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                             "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783", hex);
    TEST_ASSERT_TRUE(authPbkdf2Sha256((const uint8_t *)"Password", 8, (const uint8_t *)"NaCl", 4, 80000, out, 64));
    toHex(out, 64, hex);
    TEST_ASSERT_EQUAL_STRING("4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
                             "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d", hex);
}

static void salt16(uint8_t *s)
{
    for (int i = 0; i < 16; i++)
        s[i] = i;
}

// Record format; expected value from Python: hashlib.pbkdf2_hmac('sha256', b'correct horse', bytes(range(16)), 1000, 32)
static void test_record_format()
{
    uint8_t salt[16];
    char record[AUTH_RECORD_MAX];
    salt16(salt);
    TEST_ASSERT_TRUE(authHashCreate("correct horse", salt, 16, 1000, record, sizeof(record)));
    TEST_ASSERT_EQUAL_STRING("pbkdf2-sha256$1000$000102030405060708090a0b0c0d0e0f$"
                             "c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864", record);
    TEST_ASSERT_TRUE(authHashValid(record));
    TEST_ASSERT_NULL(strstr(record, "correct")); // no plaintext in the record
}

static void test_verify()
{
    uint8_t salt[16];
    char record[AUTH_RECORD_MAX];
    salt16(salt);
    TEST_ASSERT_TRUE(authHashCreate("s3cret-pass", salt, 16, 1000, record, sizeof(record)));
    TEST_ASSERT_TRUE(authHashVerify("s3cret-pass", record));
    TEST_ASSERT_FALSE(authHashVerify("s3cret-pasS", record));
    TEST_ASSERT_FALSE(authHashVerify("s3cret-pas", record));
    TEST_ASSERT_FALSE(authHashVerify("", record));
    TEST_ASSERT_FALSE(authHashVerify(nullptr, record));
}

static void test_salt_changes_hash()
{
    uint8_t a[16], b[16];
    char ra[AUTH_RECORD_MAX], rb[AUTH_RECORD_MAX];
    salt16(a);
    salt16(b);
    b[15] ^= 1;
    TEST_ASSERT_TRUE(authHashCreate("same password", a, 16, 1000, ra, sizeof(ra)));
    TEST_ASSERT_TRUE(authHashCreate("same password", b, 16, 1000, rb, sizeof(rb)));
    TEST_ASSERT_TRUE(strcmp(ra, rb) != 0);
    TEST_ASSERT_TRUE(authHashVerify("same password", rb));
}

static void test_malformed_records()
{
    const char *bad[] = {
        "",
        "plaintext-password",
        "pbkdf2-sha1$1000$000102030405060708090a0b0c0d0e0f$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864",
        "pbkdf2-sha256$0$000102030405060708090a0b0c0d0e0f$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864",
        "pbkdf2-sha256$x$000102030405060708090a0b0c0d0e0f$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864",
        "pbkdf2-sha256$1000$0001$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864",  // salt too short
        "pbkdf2-sha256$1000$000102030405060708090a0b0c0d0e0f$c914cc4f",                              // hash too short
        "pbkdf2-sha256$1000$000102030405060708090a0b0c0d0e0g$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864", // bad hex
        "pbkdf2-sha256$1000$000102030405060708090a0b0c0d0e0f$c914cc4f06cc6e8f46d157e3a1b5aa7abceebb17bb0444cd4c4ac16ca2ae9864$",
    };
    for (const char *r : bad)
    {
        TEST_ASSERT_FALSE_MESSAGE(authHashValid(r), r);
        TEST_ASSERT_FALSE_MESSAGE(authHashVerify("correct horse", r), r);
    }
    TEST_ASSERT_FALSE(authHashVerify("correct horse", nullptr));
}

static void test_create_rejects_small_buffer()
{
    uint8_t salt[16];
    char record[40];
    salt16(salt);
    TEST_ASSERT_FALSE(authHashCreate("pw", salt, 16, 1000, record, sizeof(record)));
}

static void test_equal()
{
    const uint8_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 4}, c[4] = {1, 2, 3, 5};
    TEST_ASSERT_TRUE(authEqual(a, b, 4));
    TEST_ASSERT_FALSE(authEqual(a, c, 4));
    TEST_ASSERT_TRUE(authEqual(a, c, 3));
    TEST_ASSERT_TRUE(authEqual(a, c, 0));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_pbkdf2_rfc7914);
    RUN_TEST(test_record_format);
    RUN_TEST(test_verify);
    RUN_TEST(test_salt_changes_hash);
    RUN_TEST(test_malformed_records);
    RUN_TEST(test_create_rejects_small_buffer);
    RUN_TEST(test_equal);
    return UNITY_END();
}
