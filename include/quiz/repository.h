#ifndef QUIZ_REPOSITORY_H
#define QUIZ_REPOSITORY_H

#include <sqlite3.h>

enum { QUIZ_SALT_BYTES = 16, QUIZ_HASH_BYTES = 32 };

typedef struct {
    sqlite3_int64 user_id;
    int iterations;
    unsigned char salt[QUIZ_SALT_BYTES];
    unsigned char hash[QUIZ_HASH_BYTES];
} QuizCredentials;

/* Returns an SQLite result code. Release *error with sqlite3_free. */
int quiz_repository_open(sqlite3 **database, const char *path, char **error);
int quiz_repository_begin(sqlite3 *database, char **error);
int quiz_repository_commit(sqlite3 *database, char **error);
void quiz_repository_rollback(sqlite3 *database);
/* A missing username returns SQLITE_NOTFOUND. */
int quiz_repository_find_user(sqlite3 *database, const char *username, QuizCredentials *credentials);
int quiz_repository_create_user(sqlite3 *database, const char *username,
                                const QuizCredentials *credentials, sqlite3_int64 created_at_ms,
                                sqlite3_int64 *user_id);

#endif
