// Unit test cho db.c: tạo/tìm tài khoản, username trùng, dữ liệu còn sau khi mở lại (AUTH-01, AUTH-03).
#include "quiz/db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                            \
            failures++;                                                     \
        }                                                                   \
    } while (0)

static void remove_database(const char *path)
{
    const char *suffixes[] = {"", "-wal", "-shm"};
    for (int i = 0; i < 3; i++) {
        char file[512];
        snprintf(file, sizeof(file), "%s%s", path, suffixes[i]);
        unlink(file);
    }
}

int main(void)
{
    char path[] = "/tmp/quiz-test-db-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        perror("mkstemp");
        return 1;
    }
    close(fd);

    unsigned char salt[SALT_LEN];
    unsigned char hash[HASH_LEN];
    memset(salt, 0x11, sizeof(salt));
    memset(hash, 0x22, sizeof(hash));

    sqlite3 *db = NULL;
    CHECK(db_open(&db, path) == DB_OK);

    int alice = 0;
    int other = 0;
    CHECK(db_create_user(db, "alice", salt, hash, 10000, &alice) == DB_OK);
    CHECK(alice > 0);
    CHECK(db_create_user(db, "alice", salt, hash, 10000, &other) == DB_DUPLICATE);
    CHECK(db_create_user(db, "bob", salt, hash, 10000, &other) == DB_OK);
    CHECK(other > alice);

    user_record user;
    CHECK(db_find_user(db, "nobody", &user) == DB_NOT_FOUND);
    sqlite3_close(db);

    // Mở lại: tài khoản vẫn còn, salt/hash giữ nguyên.
    CHECK(db_open(&db, path) == DB_OK);
    CHECK(db_find_user(db, "alice", &user) == DB_OK);
    CHECK(user.id == alice);
    CHECK(strcmp(user.username, "alice") == 0);
    CHECK(user.iterations == 10000);
    CHECK(memcmp(user.salt, salt, SALT_LEN) == 0);
    CHECK(memcmp(user.hash, hash, HASH_LEN) == 0);
    sqlite3_close(db);

    remove_database(path);
    if (failures == 0) {
        printf("test_db: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
