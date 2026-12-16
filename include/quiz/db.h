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

typedef struct {
    int id;
    int user_id;
    char mode[9];         // "PRACTICE" hoặc "ROOM"
    int room_id;          // 0 nếu không thuộc phòng
    char status[10];      // "ACTIVE", "SUBMITTED", "EXPIRED" hoặc "ABORTED"
    int question_count;
    int correct_count;    // -1 khi chưa chấm (NULL trong DB)
} attempt_record;

// Một câu của bài làm như client được thấy: không có đáp án đúng.
typedef struct {
    int question_id;
    char saved;           // đáp án đã lưu 'A'..'D', '-' nếu chưa chọn
    char text[QUESTION_TEXT_MAX + 1];
    char options[4][OPTION_TEXT_MAX + 1];
} attempt_question;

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

// Tạo bài luyện tập ACTIVE với các câu ids[0..count-1] trong một transaction.
// DB_DUPLICATE: user đang có hoạt động chưa kết thúc. DB_NOT_FOUND: có câu vừa bị tắt.
int db_create_practice(sqlite3 *db, int user_id, const int *ids, int count, int duration_sec,
                       int *attempt_id);

int db_get_attempt(sqlite3 *db, int attempt_id, attempt_record *attempt);   // DB_NOT_FOUND nếu không có

// Các câu của bài theo ordinal, kèm đáp án đã lưu. *questions là mảng malloc, người gọi free.
int db_attempt_questions(sqlite3 *db, int attempt_id, attempt_question **questions, int *count);

// Lưu đáp án 'A'..'D', hoặc xóa khi choice là '-'.
// DB_NOT_FOUND nếu question_id không thuộc bài.
int db_save_answer(sqlite3 *db, int attempt_id, int question_id, char choice);

// Chấm bằng các đáp án đã lưu và chuyển bài ACTIVE sang status ("SUBMITTED"/"EXPIRED")
// trong một transaction. DB_NOT_FOUND nếu bài không còn ACTIVE (không chấm lại).
int db_finalize_attempt(sqlite3 *db, int attempt_id, const char *status, int *correct_count);

// Tối đa max bài mới nhất của user, attempt id giảm dần.
int db_list_attempts(sqlite3 *db, int user_id, attempt_record *attempts, int max, int *count);

// Recovery khi khởi động: practice ACTIVE của lần chạy trước thành ABORTED (SERVER_RESTART).
int db_abort_active_practice(sqlite3 *db, int *count);

#endif
