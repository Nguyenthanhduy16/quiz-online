#include "quiz/auth.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <string.h>

int valid_username(const char *username)
{
    size_t len = strlen(username);
    if (len < 3 || len > 32) {
        return 0;
    }
    return strspn(username, "abcdefghijklmnopqrstuvwxyz0123456789_") == len;
}

int valid_password(const char *password)
{
    size_t len = strlen(password);
    if (len < 8 || len > 64) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)password[i];
        if (c < 33 || c > 126) {
            return 0;
        }
    }
    return 1;
}

int make_salt(unsigned char salt[SALT_LEN])
{
    return RAND_bytes(salt, SALT_LEN) == 1 ? 0 : -1;
}

int hash_password(const char *password, const unsigned char salt[SALT_LEN], int iterations,
                  unsigned char hash[HASH_LEN])
{
    int ok = PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_LEN, iterations,
                               EVP_sha256(), HASH_LEN, hash);
    return ok == 1 ? 0 : -1;
}

int verify_password(const char *password, const unsigned char salt[SALT_LEN], int iterations,
                    const unsigned char expected[HASH_LEN])
{
    unsigned char actual[HASH_LEN];
    if (hash_password(password, salt, iterations, actual) != 0) {
        return 0;
    }
    // So sánh thời gian hằng để không lộ số byte đúng qua thời gian phản hồi.
    return CRYPTO_memcmp(actual, expected, HASH_LEN) == 0;
}
