#include "quiz/repository.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char add_user[] =
    "INSERT INTO users VALUES(1,'student','pbkdf2_hmac_sha256',600000,zeroblob(16),zeroblob(32),0)";

static int integer_query(sqlite3 *database, const char *sql)
{
    sqlite3_stmt *statement = NULL;
    assert(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    assert(sqlite3_step(statement) == SQLITE_ROW);
    int value = sqlite3_column_int(statement, 0);
    assert(sqlite3_finalize(statement) == SQLITE_OK);
    return value;
}

static void test_repository(const char *path)
{
    sqlite3 *database = NULL;
    char *error = NULL;
    assert(quiz_repository_open(&database, path, &error) == SQLITE_OK);
    assert(error == NULL);
    assert(integer_query(database, "PRAGMA user_version") == 1);
    assert(integer_query(database, "PRAGMA foreign_keys") == 1);
    assert(integer_query(database, "PRAGMA synchronous") == 2);
    assert(integer_query(database, "PRAGMA busy_timeout") == 20);
    assert(integer_query(database, "SELECT count(*) FROM sqlite_schema WHERE type='table'") == 8);

    assert(quiz_repository_begin(database, &error) == SQLITE_OK);
    assert(sqlite3_exec(database, add_user, NULL, NULL, &error) == SQLITE_OK);
    quiz_repository_rollback(database);
    assert(integer_query(database, "SELECT count(*) FROM users") == 0);

    assert(quiz_repository_begin(database, &error) == SQLITE_OK);
    assert(sqlite3_exec(database, add_user, NULL, NULL, &error) == SQLITE_OK);
    assert(quiz_repository_commit(database, &error) == SQLITE_OK);
    assert(sqlite3_exec(database, "INSERT INTO answers VALUES(1, 1, 'A', 0)", NULL, NULL, NULL)
           == SQLITE_CONSTRAINT);
    assert(sqlite3_close(database) == SQLITE_OK);

    assert(quiz_repository_open(&database, path, &error) == SQLITE_OK);
    assert(integer_query(database, "SELECT count(*) FROM users") == 1);
    assert(sqlite3_exec(database, "PRAGMA user_version=2", NULL, NULL, &error) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    assert(quiz_repository_open(&database, path, &error) != SQLITE_OK);
    assert(database == NULL && error != NULL && strstr(error, "version 2") != NULL);
    sqlite3_free(error);
}

static void test_atomic_migration(const char *path)
{
    sqlite3 *database = NULL;
    assert(sqlite3_open(path, &database) == SQLITE_OK);
    assert(sqlite3_exec(database, "CREATE TABLE questions(original INTEGER);"
                                 "INSERT INTO questions VALUES(7)", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);

    char *error = NULL;
    assert(quiz_repository_open(&database, path, &error) != SQLITE_OK);
    assert(database == NULL && error != NULL);
    sqlite3_free(error);

    assert(sqlite3_open(path, &database) == SQLITE_OK);
    assert(integer_query(database, "PRAGMA user_version") == 0);
    assert(integer_query(database, "SELECT count(*) FROM sqlite_schema WHERE name='users'") == 0);
    assert(integer_query(database, "SELECT original FROM questions") == 7);
    assert(sqlite3_close(database) == SQLITE_OK);
}

int main(void)
{
    char directory[] = "/tmp/quiz-repository-XXXXXX";
    assert(mkdtemp(directory) != NULL);
    char path[sizeof(directory) + 16];
    snprintf(path, sizeof(path), "%s/quiz.db", directory);
    test_repository(path);
    assert(unlink(path) == 0);
    test_atomic_migration(path);
    assert(unlink(path) == 0);
    assert(rmdir(directory) == 0);
    puts("SQLite migration and transaction unit tests passed");
    return 0;
}
