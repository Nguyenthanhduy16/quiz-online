// Unit test cho db.c: tạo/tìm tài khoản, username trùng, dữ liệu còn sau khi mở lại (AUTH-01, AUTH-03);
// import ngân hàng câu hỏi và snapshot đề (QB-01, QB-03, QB-04, DATA-05);
// bài luyện tập: tạo, lưu đáp án, chấm, nộp lặp, recovery (PRA-02, SUB-01..03, DATA-02).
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

static question_record make_question(int id, char correct)
{
    question_record q;
    memset(&q, 0, sizeof(q));
    q.id = id;
    snprintf(q.text, sizeof(q.text), "Câu hỏi %d", id);
    for (int k = 0; k < 4; k++) {
        snprintf(q.options[k], sizeof(q.options[k]), "Lựa chọn %c", 'A' + k);
    }
    q.correct = correct;
    return q;
}

static int count_rows(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    int value = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        value = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return value;
}

static void test_questions(sqlite3 *db, int user_id)
{
    // QB-01: import một lô.
    question_record batch[3] = {make_question(3, 'A'), make_question(1, 'B'),
                                make_question(2, 'D')};
    int duplicate_id = 0;
    CHECK(db_import_questions(db, batch, 3, &duplicate_id) == DB_OK);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM questions") == 3);

    // QB-03: lô có một ID đã tồn tại bị từ chối cả lô, câu cũ không bị ghi đè.
    question_record again[2] = {make_question(4, 'A'), make_question(2, 'A')};
    snprintf(again[1].text, sizeof(again[1].text), "Nội dung mới");
    CHECK(db_import_questions(db, again, 2, &duplicate_id) == DB_DUPLICATE);
    CHECK(duplicate_id == 2);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM questions") == 3);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM questions"
                         " WHERE id = 2 AND text = 'Câu hỏi 2' AND correct_choice = 'D'") == 1);
    CHECK(sqlite3_get_autocommit(db));   // không để transaction treo

    // QB-04: chỉ lấy câu đang hoạt động, thứ tự có thể thay đổi.
    int ids[3] = {0};
    CHECK(sqlite3_exec(db, "UPDATE questions SET active = 0 WHERE id = 3", NULL, NULL, NULL) ==
          SQLITE_OK);
    CHECK(db_pick_questions(db, ids, 2) == DB_OK);
    CHECK((ids[0] == 1 && ids[1] == 2) || (ids[0] == 2 && ids[1] == 1));
    CHECK(db_pick_questions(db, ids, 3) == DB_NOT_FOUND);
    CHECK(db_pick_questions(db, ids, 0) == DB_OK);
    CHECK(db_pick_questions(db, ids, -1) == DB_ERROR);

    // QB-04: snapshot trong cùng transaction với attempt.
    char sql[256];
    snprintf(sql, sizeof(sql),
             "INSERT INTO attempts (id, user_id, mode, status, question_count, started_at_ms,"
             " ends_at_ms) VALUES (1, %d, 'PRACTICE', 'ACTIVE', 2, 0, 300000)", user_id);
    int picked[2] = {2, 1};
    CHECK(db_begin(db) == DB_OK);
    CHECK(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    CHECK(db_snapshot_questions(db, 1, picked, 2) == DB_OK);
    CHECK(db_commit(db) == DB_OK);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM attempt_questions WHERE attempt_id = 1"
                         " AND ((question_id = 2 AND ordinal = 1 AND source_question_id = 2"
                         "       AND correct_choice = 'D' AND text = 'Câu hỏi 2')"
                         "   OR (question_id = 1 AND ordinal = 2 AND correct_choice = 'B'))") == 2);

    // DATA-05: sửa ngân hàng sau khi snapshot không đổi bài đã tạo.
    CHECK(sqlite3_exec(db, "UPDATE questions SET text = 'Đã sửa', correct_choice = 'A'"
                           " WHERE id = 2", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM attempt_questions WHERE attempt_id = 1"
                         " AND question_id = 2 AND text = 'Câu hỏi 2'"
                         " AND correct_choice = 'D'") == 1);

    // Câu đã tắt không được snapshot; rollback không để lại dòng dở. (Bài này không
    // ACTIVE vì alice đã có một bài luyện tập ACTIVE, index one_active_practice chặn.)
    snprintf(sql, sizeof(sql),
             "INSERT INTO attempts (id, user_id, mode, status, question_count, started_at_ms,"
             " ends_at_ms) VALUES (2, %d, 'PRACTICE', 'EXPIRED', 2, 0, 300000)", user_id);
    int with_inactive[2] = {1, 3};
    CHECK(db_begin(db) == DB_OK);
    CHECK(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    CHECK(db_snapshot_questions(db, 2, with_inactive, 2) == DB_NOT_FOUND);
    db_rollback(db);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM attempts WHERE id = 2") == 0);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM attempt_questions WHERE attempt_id = 2") == 0);
}

static void test_practice(sqlite3 *db, int user_id)
{
    // Ngân hàng 10 câu 101..110, đáp án đúng đều là C.
    question_record bank[10];
    int ids[10];
    for (int i = 0; i < 10; i++) {
        bank[i] = make_question(101 + i, 'C');
        ids[i] = 101 + i;
    }
    int duplicate_id = 0;
    CHECK(db_import_questions(db, bank, 10, &duplicate_id) == DB_OK);

    int attempt_id = 0;
    int other_id = 0;
    CHECK(db_create_practice(db, user_id, ids, 10, 300, &attempt_id) == DB_OK);
    CHECK(attempt_id > 0);
    // Một hoạt động chưa kết thúc mỗi user; không để transaction treo khi bị từ chối.
    CHECK(db_create_practice(db, user_id, ids, 10, 300, &other_id) == DB_DUPLICATE);
    CHECK(sqlite3_get_autocommit(db));

    attempt_record attempt;
    CHECK(db_get_attempt(db, attempt_id, &attempt) == DB_OK);
    CHECK(attempt.user_id == user_id && strcmp(attempt.mode, "PRACTICE") == 0);
    CHECK(attempt.room_id == 0 && strcmp(attempt.status, "ACTIVE") == 0);
    CHECK(attempt.question_count == 10 && attempt.correct_count == -1);
    CHECK(db_get_attempt(db, 999999, &attempt) == DB_NOT_FOUND);

    // SUB-01: lưu, đổi, xóa đáp án; câu không thuộc bài bị từ chối.
    CHECK(db_save_answer(db, attempt_id, 101, 'B') == DB_OK);
    CHECK(db_save_answer(db, attempt_id, 101, 'C') == DB_OK);
    for (int id = 102; id <= 106; id++) {
        CHECK(db_save_answer(db, attempt_id, id, 'C') == DB_OK);
    }
    CHECK(db_save_answer(db, attempt_id, 107, 'A') == DB_OK);
    CHECK(db_save_answer(db, attempt_id, 108, 'D') == DB_OK);
    CHECK(db_save_answer(db, attempt_id, 109, 'C') == DB_OK);
    CHECK(db_save_answer(db, attempt_id, 109, '-') == DB_OK);   // xóa: tính là trống
    CHECK(db_save_answer(db, attempt_id, 110, '-') == DB_OK);   // xóa câu chưa chọn cũng được
    CHECK(db_save_answer(db, attempt_id, 999, 'A') == DB_NOT_FOUND);
    CHECK(db_save_answer(db, attempt_id, 1, 'A') == DB_NOT_FOUND);   // có trong ngân hàng, không thuộc bài

    attempt_question *questions = NULL;
    int count = 0;
    CHECK(db_attempt_questions(db, attempt_id, &questions, &count) == DB_OK);
    CHECK(count == 10);
    if (count == 10) {
        CHECK(questions[0].question_id == 101 && questions[0].saved == 'C');
        CHECK(questions[6].question_id == 107 && questions[6].saved == 'A');
        CHECK(questions[8].saved == '-' && questions[9].saved == '-');
        CHECK(strcmp(questions[0].text, "Câu hỏi 101") == 0);
        CHECK(strcmp(questions[0].options[3], "Lựa chọn D") == 0);
    }
    free(questions);

    // PRA-02: 6 đúng, 2 sai, 2 trống.
    int correct = -1;
    CHECK(db_finalize_attempt(db, attempt_id, "SUBMITTED", &correct) == DB_OK);
    CHECK(correct == 6);
    // SUB-03: chốt lần hai không chấm lại.
    CHECK(db_save_answer(db, attempt_id, 110, 'C') == DB_OK);   // handler chặn việc này; DB chỉ chấm một lần
    CHECK(db_finalize_attempt(db, attempt_id, "EXPIRED", &correct) == DB_NOT_FOUND);
    CHECK(sqlite3_get_autocommit(db));
    CHECK(db_get_attempt(db, attempt_id, &attempt) == DB_OK);
    CHECK(strcmp(attempt.status, "SUBMITTED") == 0 && attempt.correct_count == 6);

    // Bài đã kết thúc: được tạo bài mới.
    int second_id = 0;
    CHECK(db_create_practice(db, user_id, ids, 10, 300, &second_id) == DB_OK);
    CHECK(second_id > attempt_id);

    attempt_record list[50];
    CHECK(db_list_attempts(db, user_id, list, 50, &count) == DB_OK);
    CHECK(count == 2 && list[0].id == second_id && list[1].id == attempt_id);
    CHECK(db_list_attempts(db, user_id, list, 1, &count) == DB_OK);
    CHECK(count == 1 && list[0].id == second_id);

    // DATA-02: recovery chuyển practice ACTIVE (bài 1 của alice và bài mới) sang ABORTED.
    int aborted = 0;
    CHECK(db_abort_active_practice(db, &aborted) == DB_OK);
    CHECK(aborted == 2);
    CHECK(db_get_attempt(db, second_id, &attempt) == DB_OK);
    CHECK(strcmp(attempt.status, "ABORTED") == 0 && attempt.correct_count == -1);
    CHECK(db_get_attempt(db, attempt_id, &attempt) == DB_OK);
    CHECK(strcmp(attempt.status, "SUBMITTED") == 0 && attempt.correct_count == 6);
    CHECK(count_rows(db, "SELECT COUNT(*) FROM attempts WHERE status = 'ABORTED'"
                         " AND abort_reason = 'SERVER_RESTART' AND finalized_at_ms IS NOT NULL") == 2);
    CHECK(db_abort_active_practice(db, &aborted) == DB_OK && aborted == 0);
}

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

    test_questions(db, alice);
    test_practice(db, other);
    sqlite3_close(db);

    remove_database(path);
    if (failures == 0) {
        printf("test_db: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
