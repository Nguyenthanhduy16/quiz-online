// Truy cập SQLite. Mọi câu lệnh dùng prepared statement và bind tham số.
#ifndef QUIZ_DB_H
#define QUIZ_DB_H

#define SALT_LEN 16
#define HASH_LEN 32
#define PASSWORD_ITERATIONS 10000

#include <sqlite3.h>

enum { DB_OK = 0, DB_NOT_FOUND, DB_DUPLICATE, DB_ERROR };

typedef struct {
    int id;
    char username[33];
    int iterations;
    unsigned char salt[SALT_LEN];
    unsigned char hash[HASH_LEN];
} user_record;

// Mở DB và tạo bảng nếu chưa có. Trả về DB_OK hoặc DB_ERROR.
int db_open(sqlite3 **db, const char *path);

int db_create_user(sqlite3 *db, const char *username, const unsigned char salt[SALT_LEN],
                   const unsigned char hash[HASH_LEN], int iterations, int *user_id);
int db_find_user(sqlite3 *db, const char *username, user_record *user);

#endif
