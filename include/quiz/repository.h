#ifndef QUIZ_REPOSITORY_H
#define QUIZ_REPOSITORY_H

#include <sqlite3.h>

/* Returns an SQLite result code. Release *error with sqlite3_free. */
int quiz_repository_open(sqlite3 **database, const char *path, char **error);
int quiz_repository_begin(sqlite3 *database, char **error);
int quiz_repository_commit(sqlite3 *database, char **error);
void quiz_repository_rollback(sqlite3 *database);

#endif
