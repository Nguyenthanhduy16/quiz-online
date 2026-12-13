// Kiểm tra username/password và băm mật khẩu bằng PBKDF2-HMAC-SHA256.
#ifndef QUIZ_AUTH_H
#define QUIZ_AUTH_H

#define SALT_LEN 16
#define HASH_LEN 32
#define PASSWORD_ITERATIONS 10000

int valid_username(const char *username);   // 3-32 ký tự [a-z0-9_]
int valid_password(const char *password);   // 8-64 ký tự ASCII nhìn thấy được

int make_salt(unsigned char salt[SALT_LEN]);   // 0 nếu thành công
int hash_password(const char *password, const unsigned char salt[SALT_LEN], int iterations,
                  unsigned char hash[HASH_LEN]);   // 0 nếu thành công

// Trả về 1 nếu password khớp với hash đã lưu.
int verify_password(const char *password, const unsigned char salt[SALT_LEN], int iterations,
                    const unsigned char expected[HASH_LEN]);

#endif
