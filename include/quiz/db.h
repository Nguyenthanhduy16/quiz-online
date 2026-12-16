// Truy cập SQLite. Mọi câu lệnh dùng prepared statement và bind tham số.
#ifndef QUIZ_DB_H
#define QUIZ_DB_H

#include "quiz/auth.h"
#include "quiz/questions.h"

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

// Transaction: BEGIN IMMEDIATE giữ khóa ghi ngay từ đầu.
int db_begin(sqlite3 *db);
int db_commit(sqlite3 *db);   // lỗi thì tự rollback
void db_rollback(sqlite3 *db);

// Thêm cả lô câu hỏi trong một transaction. ID đã có trong DB thì trả về
// DB_DUPLICATE, ghi ID đó vào *duplicate_id và không thêm câu nào.
int db_import_questions(sqlite3 *db, const question_record *questions, int count,
                        int *duplicate_id);

// Chọn count câu đang dùng, không lặp. Mảng ids phải có đủ count phần tử.
// DB_NOT_FOUND nếu ngân hàng không đủ câu.
int db_pick_questions(sqlite3 *db, int *ids, int count);

// Chép nội dung các câu ids[0..count-1] từ ngân hàng sang attempt_questions,
// ordinal từ 1. Không tự mở transaction: gọi giữa db_begin và db_commit cùng
// với việc tạo attempt. Câu không còn active thì trả về DB_NOT_FOUND.
int db_snapshot_questions(sqlite3 *db, int attempt_id, const int *ids, int count);

#endif
