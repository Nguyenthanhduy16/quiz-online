// Unit test cho kiểm tra username/password và băm mật khẩu (AUTH-01, AUTH-02).
#include "quiz/auth.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                            \
            failures++;                                                     \
        }                                                                   \
    } while (0)

static void test_username_rules(void)
{
    CHECK(valid_username("abc"));
    CHECK(valid_username("student_01"));
    CHECK(valid_username("abcdefghijklmnopqrstuvwxyz012345"));    // 32 ký tự
    CHECK(!valid_username("ab"));                                 // 2 ký tự
    CHECK(!valid_username("abcdefghijklmnopqrstuvwxyz0123456"));  // 33 ký tự
    CHECK(!valid_username("Alice"));                              // chữ hoa
    CHECK(!valid_username("al-ice"));
}

static void test_password_rules(void)
{
    CHECK(valid_password("12345678"));                            // 8 ký tự
    CHECK(valid_password("P@ss_w0rd!"));
    CHECK(!valid_password("1234567"));                            // 7 ký tự
    char longest[65];
    memset(longest, 'x', 64);
    longest[64] = '\0';
    CHECK(valid_password(longest));                               // 64 ký tự
    char too_long[66];
    memset(too_long, 'x', 65);
    too_long[65] = '\0';
    CHECK(!valid_password(too_long));                             // 65 ký tự
    CHECK(!valid_password("m\xe1\xba\xadt kh\xe1\xba\xa9u"));     // không phải ASCII
}

static void test_hash_and_verify(void)
{
    unsigned char salt[SALT_LEN];
    unsigned char other_salt[SALT_LEN];
    unsigned char hash[HASH_LEN];
    unsigned char other_hash[HASH_LEN];
    CHECK(make_salt(salt) == 0);
    CHECK(make_salt(other_salt) == 0);
    CHECK(memcmp(salt, other_salt, SALT_LEN) != 0);   // salt ngẫu nhiên

    CHECK(hash_password("12345678", salt, PASSWORD_ITERATIONS, hash) == 0);
    CHECK(verify_password("12345678", salt, PASSWORD_ITERATIONS, hash));
    CHECK(!verify_password("12345679", salt, PASSWORD_ITERATIONS, hash));

    // Cùng mật khẩu, khác salt thì khác hash.
    CHECK(hash_password("12345678", other_salt, PASSWORD_ITERATIONS, other_hash) == 0);
    CHECK(memcmp(hash, other_hash, HASH_LEN) != 0);
}

int main(void)
{
    test_username_rules();
    test_password_rules();
    test_hash_and_verify();
    if (failures == 0) {
        printf("test_auth: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
