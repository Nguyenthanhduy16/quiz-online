#include "quiz/db.h"
#include "quiz/common.h"

#include <stdio.h>
#include <string.h>

// Lược đồ đầy đủ theo docs/04-DU_LIEU.md. Chạy mỗi lần khởi động; bảng đã có thì bỏ qua.
static const char *SCHEMA =
    "CREATE TABLE IF NOT EXISTS users ("
    "  id INTEGER PRIMARY KEY,"
    "  username TEXT NOT NULL UNIQUE,"
    "  password_algorithm TEXT NOT NULL,"
    "  password_iterations INTEGER NOT NULL,"
    "  password_salt BLOB NOT NULL,"
    "  password_hash BLOB NOT NULL,"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS questions ("
    "  id INTEGER PRIMARY KEY,"
    "  text TEXT NOT NULL,"
    "  option_a TEXT NOT NULL, option_b TEXT NOT NULL,"
    "  option_c TEXT NOT NULL, option_d TEXT NOT NULL,"
    "  correct_choice TEXT NOT NULL CHECK (correct_choice IN ('A','B','C','D')),"
    "  active INTEGER NOT NULL DEFAULT 1,"
    "  updated_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS rooms ("
    "  id INTEGER PRIMARY KEY,"
    "  owner_id INTEGER NOT NULL REFERENCES users(id),"
    "  state TEXT NOT NULL CHECK (state IN ('WAITING','RUNNING','FINISHED')),"
    "  question_count INTEGER NOT NULL,"
    "  duration_sec INTEGER NOT NULL,"
    "  capacity INTEGER NOT NULL,"
    "  created_at_ms INTEGER NOT NULL,"
    "  started_at_ms INTEGER,"
    "  ends_at_ms INTEGER,"
    "  finished_at_ms INTEGER,"
    "  finish_reason TEXT"
    ");"
    "CREATE TABLE IF NOT EXISTS room_members ("
    "  room_id INTEGER NOT NULL REFERENCES rooms(id),"
    "  user_id INTEGER NOT NULL REFERENCES users(id),"
    "  joined_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (room_id, user_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS room_questions ("
    "  room_id INTEGER NOT NULL REFERENCES rooms(id),"
    "  question_id INTEGER NOT NULL,"
    "  ordinal INTEGER NOT NULL,"
    "  source_question_id INTEGER NOT NULL,"
    "  text TEXT NOT NULL,"
    "  option_a TEXT NOT NULL, option_b TEXT NOT NULL,"
    "  option_c TEXT NOT NULL, option_d TEXT NOT NULL,"
    "  correct_choice TEXT NOT NULL,"
    "  PRIMARY KEY (room_id, question_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS attempts ("
    "  id INTEGER PRIMARY KEY,"
    "  user_id INTEGER NOT NULL REFERENCES users(id),"
    "  mode TEXT NOT NULL CHECK (mode IN ('PRACTICE','ROOM')),"
    "  room_id INTEGER REFERENCES rooms(id),"
    "  status TEXT NOT NULL CHECK (status IN ('ACTIVE','SUBMITTED','EXPIRED','ABORTED')),"
    "  question_count INTEGER NOT NULL,"
    "  started_at_ms INTEGER NOT NULL,"
    "  ends_at_ms INTEGER NOT NULL,"
    "  finalized_at_ms INTEGER,"
    "  correct_count INTEGER,"
    "  abort_reason TEXT,"
    "  UNIQUE (room_id, user_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS attempt_questions ("
    "  attempt_id INTEGER NOT NULL REFERENCES attempts(id),"
    "  question_id INTEGER NOT NULL,"
    "  ordinal INTEGER NOT NULL,"
    "  source_question_id INTEGER NOT NULL,"
    "  text TEXT NOT NULL,"
    "  option_a TEXT NOT NULL, option_b TEXT NOT NULL,"
    "  option_c TEXT NOT NULL, option_d TEXT NOT NULL,"
    "  correct_choice TEXT NOT NULL,"
    "  PRIMARY KEY (attempt_id, question_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS answers ("
    "  attempt_id INTEGER NOT NULL,"
    "  question_id INTEGER NOT NULL,"
    "  choice TEXT NOT NULL CHECK (choice IN ('A','B','C','D')),"
    "  saved_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (attempt_id, question_id),"
    "  FOREIGN KEY (attempt_id, question_id)"
    "    REFERENCES attempt_questions(attempt_id, question_id)"
    ");";

int db_open(sqlite3 **db, const char *path)
{
    if (sqlite3_open(path, db) != SQLITE_OK) {
        fprintf(stderr, "Open database %s: %s\n", path, sqlite3_errmsg(*db));
        sqlite3_close(*db);
        *db = NULL;
        return DB_ERROR;
    }
    sqlite3_busy_timeout(*db, 1000);

    char *error = NULL;
    if (sqlite3_exec(*db, "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL;",
                     NULL, NULL, &error) != SQLITE_OK ||
        sqlite3_exec(*db, SCHEMA, NULL, NULL, &error) != SQLITE_OK) {
        fprintf(stderr, "Prepare database %s: %s\n", path, error);
        sqlite3_free(error);
        sqlite3_close(*db);
        *db = NULL;
        return DB_ERROR;
    }
    return DB_OK;
}

int db_create_user(sqlite3 *db, const char *username, const unsigned char salt[SALT_LEN],
                   const unsigned char hash[HASH_LEN], int iterations, int *user_id)
{
    const char *sql =
        "INSERT INTO users (username, password_algorithm, password_iterations,"
        " password_salt, password_hash, created_at_ms)"
        " VALUES (?, 'pbkdf2_hmac_sha256', ?, ?, ?, ?)";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return DB_ERROR;
    }
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, iterations);
    sqlite3_bind_blob(stmt, 3, salt, SALT_LEN, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 4, hash, HASH_LEN, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, wall_ms());

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_CONSTRAINT) {
        return DB_DUPLICATE;   // username đã tồn tại (ràng buộc UNIQUE)
    }
    if (rc != SQLITE_DONE) {
        return DB_ERROR;
    }
    *user_id = (int)sqlite3_last_insert_rowid(db);
    return DB_OK;
}

int db_find_user(sqlite3 *db, const char *username, user_record *user)
{
    const char *sql =
        "SELECT id, username, password_iterations, password_salt, password_hash"
        " FROM users WHERE username = ?";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return DB_ERROR;
    }
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);

    int result = DB_ERROR;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        result = DB_NOT_FOUND;
    } else if (rc == SQLITE_ROW && sqlite3_column_bytes(stmt, 3) == SALT_LEN &&
               sqlite3_column_bytes(stmt, 4) == HASH_LEN) {
        user->id = sqlite3_column_int(stmt, 0);
        snprintf(user->username, sizeof(user->username), "%s",
                 (const char *)sqlite3_column_text(stmt, 1));
        user->iterations = sqlite3_column_int(stmt, 2);
        memcpy(user->salt, sqlite3_column_blob(stmt, 3), SALT_LEN);
        memcpy(user->hash, sqlite3_column_blob(stmt, 4), HASH_LEN);
        result = DB_OK;
    }
    sqlite3_finalize(stmt);
    return result;
}
