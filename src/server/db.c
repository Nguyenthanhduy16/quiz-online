#include "quiz/db.h"
#include "quiz/common.h"

#include <stdio.h>
#include <stdlib.h>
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
    "  active INTEGER NOT NULL DEFAULT 1 CHECK (active IN (0,1)),"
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

int db_begin(sqlite3 *db)
{
    return sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK ? DB_OK : DB_ERROR;
}

int db_commit(sqlite3 *db)
{
    if (sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
        db_rollback(db);
        return DB_ERROR;
    }
    return DB_OK;
}

void db_rollback(sqlite3 *db)
{
    if (!sqlite3_get_autocommit(db)) {   // chỉ rollback khi còn transaction đang mở
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    }
}

int db_import_questions(sqlite3 *db, const question_record *questions, int count,
                        int *duplicate_id)
{
    const char *sql =
        "INSERT INTO questions (id, text, option_a, option_b, option_c, option_d,"
        " correct_choice, active, updated_at_ms) VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?)";
    sqlite3_stmt *stmt = NULL;
    if (db_begin(db) != DB_OK) {
        return DB_ERROR;
    }
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        db_rollback(db);
        return DB_ERROR;
    }

    int result = DB_OK;
    int64_t now = wall_ms();
    for (int i = 0; i < count && result == DB_OK; i++) {
        const question_record *q = &questions[i];
        char correct[2] = {q->correct, '\0'};
        sqlite3_bind_int(stmt, 1, q->id);
        sqlite3_bind_text(stmt, 2, q->text, -1, SQLITE_STATIC);
        for (int k = 0; k < 4; k++) {
            sqlite3_bind_text(stmt, 3 + k, q->options[k], -1, SQLITE_STATIC);
        }
        sqlite3_bind_text(stmt, 7, correct, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 8, now);

        int rc = sqlite3_step(stmt);
        if (rc == SQLITE_CONSTRAINT) {
            *duplicate_id = q->id;   // id là PRIMARY KEY: câu này đã có trong DB
            result = DB_DUPLICATE;
        } else if (rc != SQLITE_DONE) {
            result = DB_ERROR;
        }
        sqlite3_reset(stmt);
    }
    sqlite3_finalize(stmt);

    if (result != DB_OK) {
        db_rollback(db);
        return result;
    }
    return db_commit(db);
}

int db_active_question_ids(sqlite3 *db, int **ids, int *count)
{
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id FROM questions WHERE active = 1 ORDER BY id",
                           -1, &stmt, NULL) != SQLITE_OK) {
        return DB_ERROR;
    }

    int *list = NULL;
    int used = 0;
    int capacity = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (used == capacity) {
            int new_capacity = capacity == 0 ? 64 : capacity * 2;
            int *bigger = realloc(list, (size_t)new_capacity * sizeof(*list));
            if (bigger == NULL) {
                break;
            }
            list = bigger;
            capacity = new_capacity;
        }
        list[used++] = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        free(list);
        return DB_ERROR;
    }
    *ids = list;
    *count = used;
    return DB_OK;
}

int db_snapshot_questions(sqlite3 *db, int attempt_id, const int *ids, int count)
{
    const char *sql =
        "INSERT INTO attempt_questions (attempt_id, question_id, ordinal, source_question_id,"
        " text, option_a, option_b, option_c, option_d, correct_choice)"
        " SELECT ?, id, ?, id, text, option_a, option_b, option_c, option_d, correct_choice"
        " FROM questions WHERE id = ? AND active = 1";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return DB_ERROR;
    }

    int result = DB_OK;
    for (int i = 0; i < count && result == DB_OK; i++) {
        sqlite3_bind_int(stmt, 1, attempt_id);
        sqlite3_bind_int(stmt, 2, i + 1);
        sqlite3_bind_int(stmt, 3, ids[i]);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            result = DB_ERROR;
        } else if (sqlite3_changes(db) != 1) {
            result = DB_NOT_FOUND;   // câu đã bị xóa hoặc tắt sau khi chọn
        }
        sqlite3_reset(stmt);
    }
    sqlite3_finalize(stmt);
    return result;
}
