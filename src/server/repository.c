#include "quiz/repository.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { SCHEMA_VERSION = 1, BUSY_TIMEOUT_MS = 20 };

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
