#include "quiz/repository.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { SCHEMA_VERSION = 1, BUSY_TIMEOUT_MS = 20 };

#define PASSWORD_ALGORITHM "pbkdf2_hmac_sha256"

static const char migration_001[] = {
#include "migration_001.h"
};

int quiz_repository_begin(sqlite3 *database, char **error)
{
    return sqlite3_exec(database, "BEGIN IMMEDIATE", NULL, NULL, error);
}

int quiz_repository_commit(sqlite3 *database, char **error)
{
    return sqlite3_exec(database, "COMMIT", NULL, NULL, error);
}

void quiz_repository_rollback(sqlite3 *database)
{
    sqlite3_exec(database, "ROLLBACK", NULL, NULL, NULL);
}

static int read_integer(sqlite3 *database, const char *sql, int *value)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW && sqlite3_column_type(statement, 0) == SQLITE_INTEGER) {
            *value = sqlite3_column_int(statement, 0);
            result = SQLITE_OK;
        } else if (result == SQLITE_ROW || result == SQLITE_DONE) {
            result = SQLITE_ERROR;
        }
    }
    int finalized = sqlite3_finalize(statement);
    return result == SQLITE_OK ? finalized : result;
}

static int enable_wal(sqlite3 *database)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(database, "PRAGMA journal_mode=WAL", -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW) {
            const char *mode = (const char *)sqlite3_column_text(statement, 0);
            result = mode != NULL && strcmp(mode, "wal") == 0 ? SQLITE_OK : SQLITE_ERROR;
        } else if (result == SQLITE_DONE) {
            result = SQLITE_ERROR;
        }
    }
    int finalized = sqlite3_finalize(statement);
    return result == SQLITE_OK ? finalized : result;
}

static int check_pragma(sqlite3 *database, const char *sql, int expected, char **error)
{
    int actual;
    int result = read_integer(database, sql, &actual);
    if (result != SQLITE_OK || actual != expected) {
        *error = sqlite3_mprintf("Could not verify %s = %d", sql, expected);
        return result == SQLITE_OK ? SQLITE_ERROR : result;
    }
    return SQLITE_OK;
}

static int configure(sqlite3 *database, char **error)
{
    int result = sqlite3_busy_timeout(database, BUSY_TIMEOUT_MS);
    if (result == SQLITE_OK) {
        result = enable_wal(database);
        if (result != SQLITE_OK) {
            *error = sqlite3_mprintf("Could not enable SQLite WAL mode");
        }
    }
    if (result == SQLITE_OK) {
        result = sqlite3_exec(database, "PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;",
                              NULL, NULL, error);
    }
    if (result == SQLITE_OK) {
        result = check_pragma(database, "PRAGMA foreign_keys", 1, error);
    }
    if (result == SQLITE_OK) {
        result = check_pragma(database, "PRAGMA synchronous", 2, error);
    }
    if (result == SQLITE_OK) {
        result = check_pragma(database, "PRAGMA busy_timeout", BUSY_TIMEOUT_MS, error);
    }
    return result;
}

static int migrate(sqlite3 *database, char **error)
{
    int result = quiz_repository_begin(database, error);
    if (result != SQLITE_OK) {
        return result;
    }

    int version;
    result = read_integer(database, "PRAGMA user_version", &version);
    if (result == SQLITE_OK && version == 0) {
        result = sqlite3_exec(database, migration_001, NULL, NULL, error);
        if (result == SQLITE_OK) {
            result = sqlite3_exec(database, "PRAGMA user_version=1", NULL, NULL, error);
        }
    } else if (result == SQLITE_OK && version != SCHEMA_VERSION) {
        *error = sqlite3_mprintf("Unsupported SQLite schema version %d", version);
        result = SQLITE_ERROR;
    }

    if (result == SQLITE_OK) {
        result = quiz_repository_commit(database, error);
    }
    if (result != SQLITE_OK) {
        quiz_repository_rollback(database);
    }
    return result;
}

int quiz_repository_open(sqlite3 **database, const char *path, char **error)
{
    *error = NULL;
    int result = sqlite3_open_v2(path, database, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (result == SQLITE_OK) {
        result = configure(*database, error);
    }
    if (result == SQLITE_OK) {
        result = migrate(*database, error);
    }
    if (result != SQLITE_OK) {
        if (*error == NULL) {
            *error = sqlite3_mprintf("%s", *database == NULL ? sqlite3_errstr(result)
                                                            : sqlite3_errmsg(*database));
        }
        sqlite3_close(*database);
        *database = NULL;
    }
    return result;
}

int quiz_repository_find_user(sqlite3 *database, const char *username, QuizCredentials *credentials)
{
    const char *sql = "SELECT id, password_iterations, password_salt, password_hash "
                      "FROM users WHERE username = ? AND password_algorithm = '" PASSWORD_ALGORITHM "'";
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_bind_text(statement, 1, username, -1, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
    }
    if (result == SQLITE_ROW) {
        sqlite3_int64 iterations = sqlite3_column_int64(statement, 1);
        const void *salt = sqlite3_column_blob(statement, 2);
        const void *hash = sqlite3_column_blob(statement, 3);
        if (iterations < 1 || iterations > INT_MAX || salt == NULL || hash == NULL ||
            sqlite3_column_bytes(statement, 2) != QUIZ_SALT_BYTES ||
            sqlite3_column_bytes(statement, 3) != QUIZ_HASH_BYTES) {
            result = SQLITE_CORRUPT;
        } else {
            credentials->user_id = sqlite3_column_int64(statement, 0);
            credentials->iterations = (int)iterations;
            memcpy(credentials->salt, salt, QUIZ_SALT_BYTES);
            memcpy(credentials->hash, hash, QUIZ_HASH_BYTES);
            result = SQLITE_OK;
        }
    } else if (result == SQLITE_DONE) {
        result = SQLITE_NOTFOUND;
    }
    int finalized = sqlite3_finalize(statement);
    return result == SQLITE_OK ? finalized : result;
}

int quiz_repository_create_user(sqlite3 *database, const char *username,
                                const QuizCredentials *credentials, sqlite3_int64 created_at_ms,
                                sqlite3_int64 *user_id)
{
    const char *sql = "INSERT INTO users (username, password_algorithm, password_iterations, "
                      "password_salt, password_hash, created_at_ms) VALUES (?, '"
                      PASSWORD_ALGORITHM "', ?, ?, ?, ?)";
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result == SQLITE_OK) {
        result = sqlite3_bind_text(statement, 1, username, -1, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_bind_int(statement, 2, credentials->iterations);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_bind_blob(statement, 3, credentials->salt, QUIZ_SALT_BYTES, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_bind_blob(statement, 4, credentials->hash, QUIZ_HASH_BYTES, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_bind_int64(statement, 5, created_at_ms);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement);
        if (result == SQLITE_CONSTRAINT) {
            result = sqlite3_extended_errcode(database);
        }
    }
    int finalized = sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        return result;
    }
    if (finalized == SQLITE_OK) {
        *user_id = sqlite3_last_insert_rowid(database);
    }
    return finalized;
}
