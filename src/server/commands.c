// Xử lý từng lệnh của giao thức text: tách token rồi gọi handle_<lệnh> tương ứng.
#include "quiz/commands.h"
#include "quiz/attempts.h"
#include "quiz/auth.h"
#include "quiz/db.h"
#include "quiz/log.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOKENS 8
#define ATTEMPT_LIST_MAX 50

// Tách line thành các token cách nhau bởi dấu cách/tab.
// Trả về tổng số token (có thể lớn hơn max; khi đó chỉ max token đầu được lưu).
static int split_tokens(char *line, char *tokens[], int max)
{
    int count = 0;
    char *save = NULL;
    for (char *token = strtok_r(line, " \t", &save); token != NULL;
         token = strtok_r(NULL, " \t", &save)) {
        if (count < max) {
            tokens[count] = token;
        }
        count++;
    }
    return count;
}

static void handle_ping(client_t *client, int argc)
{
    if (argc != 1) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    reply(client, "200 OK PONG");
}

static void handle_quit(client_t *client, int argc)
{
    if (argc != 1) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    reply(client, "200 OK BYE");
    client->closing = 1;   // server.c đóng kết nối sau khi gửi xong
}

static void handle_register(server_t *server, client_t *client, int argc, char **argv)
{
    if (argc != 3) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    if (client->user_id != 0) {
        reply(client, "409 CONFLICT ALREADY_LOGGED_IN");
        return;
    }
    const char *username = argv[1];
    const char *password = argv[2];
    if (!valid_username(username) || !valid_password(password)) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        log_write("WARN", "REGISTER", "conn=%d result=INVALID_ARGUMENT", client->id);
        return;
    }

    unsigned char salt[SALT_LEN];
    unsigned char hash[HASH_LEN];
    if (make_salt(salt) != 0 || hash_password(password, salt, PASSWORD_ITERATIONS, hash) != 0) {
        reply(client, "500 SERVER_ERROR INTERNAL_ERROR");
        log_write("WARN", "REGISTER", "conn=%d result=INTERNAL_ERROR", client->id);
        return;
    }

    int user_id = 0;
    int result = db_create_user(server->db, username, salt, hash, PASSWORD_ITERATIONS, &user_id);
    if (result == DB_DUPLICATE) {
        reply(client, "409 CONFLICT USERNAME_TAKEN");
        log_write("WARN", "REGISTER", "conn=%d username=%s result=USERNAME_TAKEN",
                  client->id, username);
    } else if (result != DB_OK) {
        reply(client, "500 SERVER_ERROR STORAGE_ERROR");
        log_write("WARN", "REGISTER", "conn=%d result=STORAGE_ERROR", client->id);
    } else {
        reply(client, "200 OK REGISTERED %d", user_id);
        log_write("INFO", "REGISTER", "conn=%d user=%d username=%s result=OK",
                  client->id, user_id, username);
    }
}

static void handle_login(server_t *server, client_t *client, int argc, char **argv)
{
    if (argc != 3) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    if (client->user_id != 0) {
        reply(client, "409 CONFLICT ALREADY_LOGGED_IN");
        return;
    }

    // Sai username hay sai mật khẩu đều trả cùng một lỗi.
    user_record user;
    int found = valid_username(argv[1]) ? db_find_user(server->db, argv[1], &user) : DB_NOT_FOUND;
    if (found == DB_ERROR) {
        reply(client, "500 SERVER_ERROR STORAGE_ERROR");
        log_write("WARN", "LOGIN", "conn=%d result=STORAGE_ERROR", client->id);
        return;
    }
    if (found == DB_NOT_FOUND ||
        !verify_password(argv[2], user.salt, user.iterations, user.hash)) {
        reply(client, "401 UNAUTHORIZED INVALID_CREDENTIALS");
        log_write("WARN", "LOGIN", "conn=%d result=INVALID_CREDENTIALS", client->id);
        return;
    }

    // Mỗi tài khoản chỉ có một phiên: từ chối nếu đang đăng nhập ở kết nối khác.
    if (find_user_client(server, user.id) != NULL) {
        reply(client, "409 CONFLICT SESSION_EXISTS");
        log_write("WARN", "LOGIN", "conn=%d user=%d result=SESSION_EXISTS", client->id, user.id);
        return;
    }
    client->user_id = user.id;
    strcpy(client->username, user.username);
    reply(client, "200 OK LOGGED_IN %d %s", user.id, user.username);
    log_write("INFO", "LOGIN", "conn=%d user=%d username=%s result=OK",
              client->id, user.id, user.username);
}

static void handle_logout(client_t *client, int argc)
{
    if (argc != 1) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    if (client->user_id == 0) {
        reply(client, "401 UNAUTHORIZED AUTH_REQUIRED");
        return;
    }
    log_write("INFO", "LOGOUT", "conn=%d user=%d result=OK", client->id, client->user_id);
    client->user_id = 0;
    client->username[0] = '\0';
    reply(client, "200 OK LOGGED_OUT");
}

// ---------------------------------------------------------------------------
// Bài làm: PRACTICE, ANSWER, SUBMIT, ATTEMPT_LIST, ATTEMPT_GET, RESULT (M2)
// ---------------------------------------------------------------------------

// Số nguyên dương theo quy tắc giao thức: chỉ chữ số, không có số 0 ở đầu, tối đa INT_MAX.
static int parse_positive(const char *text, int *value)
{
    size_t len = strlen(text);
    if (len == 0 || len > 10 || text[0] == '0' || strspn(text, "0123456789") != len) {
        return -1;
    }
    long long number = strtoll(text, NULL, 10);
    if (number > INT_MAX) {
        return -1;
    }
    *value = (int)number;
    return 0;
}

static void storage_error(client_t *client, const char *command)
{
    reply(client, "500 SERVER_ERROR STORAGE_ERROR");
    log_write("WARN", "STORAGE_ERROR", "conn=%d user=%d command=%s",
              client->id, client->user_id, command);
}

// Đọc bài và kiểm tra bài thuộc người đang đăng nhập.
// Trả về 1 nếu dùng được; nếu không thì đã trả lỗi và trả về 0.
static int load_own_attempt(server_t *server, client_t *client, const char *command,
                            int attempt_id, attempt_record *attempt)
{
    int result = db_get_attempt(server->db, attempt_id, attempt);
    if (result == DB_NOT_FOUND) {
        reply(client, "404 NOT_FOUND ATTEMPT_NOT_FOUND");
        return 0;
    }
    if (result != DB_OK) {
        storage_error(client, command);
        return 0;
    }
    if (attempt->user_id != client->user_id) {
        reply(client, "403 FORBIDDEN NOT_OWNER");
        log_write("WARN", "PERMISSION_DENIED", "conn=%d user=%d command=%s attempt=%d reason=NOT_OWNER",
                  client->id, client->user_id, command, attempt_id);
        return 0;
    }
    return 1;
}

// Bài luyện tập công bố điểm ngay khi chốt; bài phòng chờ phòng kết thúc (M4).
static int is_published(const attempt_record *attempt)
{
    return strcmp(attempt->mode, "PRACTICE") == 0;
}

static void score_text(const attempt_record *attempt, char *out, size_t size)
{
    format_score(out, size, attempt->status, attempt->correct_count, attempt->question_count,
                 is_published(attempt));
}

// Khối bài làm: "200 OK ATTEMPT <id> <status> <remaining_sec> <N>" + N dòng Q.
// Không có đáp án đúng.
static void send_attempt_block(server_t *server, client_t *client, const attempt_record *attempt,
                               int64_t now)
{
    attempt_question *questions = NULL;
    int count = 0;
    if (db_attempt_questions(server->db, attempt->id, &questions, &count) != DB_OK) {
        storage_error(client, "ATTEMPT");
        return;
    }
    int remaining = 0;
    attempt_timer *timer = timer_find(&server->timers, attempt->id);
    if (strcmp(attempt->status, "ACTIVE") == 0 && timer != NULL) {
        remaining = remaining_sec(timer->deadline_ms, now);
    }
    reply(client, "200 OK ATTEMPT %d %s %d %d", attempt->id, attempt->status, remaining, count);
    for (int i = 0; i < count; i++) {
        attempt_question *q = &questions[i];
        reply(client, "Q %d %c %s|%s|%s|%s|%s", q->question_id, q->saved, q->text,
              q->options[0], q->options[1], q->options[2], q->options[3]);
    }
    free(questions);
}

static void handle_practice(server_t *server, client_t *client, int argc)
{
    if (argc != 1) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }

    int ids[PRACTICE_QUESTION_COUNT];
    int result = db_pick_questions(server->db, ids, PRACTICE_QUESTION_COUNT);
    if (result == DB_NOT_FOUND) {
        reply(client, "409 CONFLICT QUESTION_BANK_INSUFFICIENT");
        log_write("WARN", "PRACTICE_STARTED", "conn=%d user=%d result=QUESTION_BANK_INSUFFICIENT",
                  client->id, client->user_id);
        return;
    }
    if (result != DB_OK) {
        storage_error(client, "PRACTICE");
        return;
    }
    if (server->timers.count == MAX_ACTIVE_ATTEMPTS) {
        reply(client, "503 BUSY LIMIT_EXCEEDED");
        log_write("WARN", "PRACTICE_STARTED", "conn=%d user=%d result=LIMIT_EXCEEDED",
                  client->id, client->user_id);
        return;
    }

    int attempt_id = 0;
    result = db_create_practice(server->db, client->user_id, ids, PRACTICE_QUESTION_COUNT,
                                PRACTICE_DURATION_SEC, &attempt_id);
    if (result == DB_DUPLICATE) {
        reply(client, "409 CONFLICT ACTIVITY_CONFLICT");
        log_write("WARN", "PRACTICE_STARTED", "conn=%d user=%d result=ACTIVITY_CONFLICT",
                  client->id, client->user_id);
        return;
    }
    if (result != DB_OK) {
        storage_error(client, "PRACTICE");
        return;
    }

    // Bắt đầu tính giờ sau khi transaction tạo bài đã commit.
    int64_t now = now_ms();
    timer_add(&server->timers, attempt_id, client->user_id,
              now + (int64_t)PRACTICE_DURATION_SEC * 1000);
    log_write("INFO", "PRACTICE_STARTED", "conn=%d user=%d attempt=%d questions=%d duration=%d",
              client->id, client->user_id, attempt_id, PRACTICE_QUESTION_COUNT,
              PRACTICE_DURATION_SEC);

    attempt_record attempt = {
        .id = attempt_id, .user_id = client->user_id, .mode = "PRACTICE", .status = "ACTIVE",
        .question_count = PRACTICE_QUESTION_COUNT, .correct_count = -1,
    };
    send_attempt_block(server, client, &attempt, now);
}

static void handle_answer(server_t *server, client_t *client, int argc, char **argv)
{
    int attempt_id = 0;
    int question_id = 0;
    if (argc != 4 || parse_positive(argv[1], &attempt_id) != 0 ||
        parse_positive(argv[2], &question_id) != 0 || strlen(argv[3]) != 1 ||
        strchr("ABCD-", argv[3][0]) == NULL) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    char choice = argv[3][0];

    attempt_record attempt;
    if (!load_own_attempt(server, client, "ANSWER", attempt_id, &attempt)) {
        return;
    }
    if (strcmp(attempt.status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
        return;
    }
    if (strcmp(attempt.status, "ACTIVE") != 0) {
        reply(client, "409 CONFLICT ATTEMPT_FINALIZED");
        return;
    }
    attempt_timer *timer = timer_find(&server->timers, attempt_id);
    if (timer == NULL) {
        reply(client, "500 SERVER_ERROR INTERNAL_ERROR");
        log_write("WARN", "ANSWER", "conn=%d attempt=%d result=NO_TIMER", client->id, attempt_id);
        return;
    }
    if (deadline_passed(timer->deadline_ms, now_ms())) {
        reply(client, "409 CONFLICT DEADLINE_EXCEEDED");
        return;
    }

    int result = db_save_answer(server->db, attempt_id, question_id, choice);
    if (result == DB_NOT_FOUND) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");   // câu không thuộc bài
        return;
    }
    if (result != DB_OK) {
        storage_error(client, "ANSWER");
        return;
    }
    reply(client, "200 OK SAVED %d %d %c", attempt_id, question_id, choice);
}

static void handle_submit(server_t *server, client_t *client, int argc, char **argv)
{
    int attempt_id = 0;
    if (argc != 2 || parse_positive(argv[1], &attempt_id) != 0) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    attempt_record attempt;
    if (!load_own_attempt(server, client, "SUBMIT", attempt_id, &attempt)) {
        return;
    }
    if (strcmp(attempt.status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
        return;
    }

    int expired_now = 0;
    if (strcmp(attempt.status, "ACTIVE") == 0) {
        attempt_timer *timer = timer_find(&server->timers, attempt_id);
        if (timer == NULL) {
            reply(client, "500 SERVER_ERROR INTERNAL_ERROR");
            log_write("WARN", "SUBMIT", "conn=%d attempt=%d result=NO_TIMER", client->id, attempt_id);
            return;
        }
        // Tới deadline rồi mới nộp: vẫn chấm bằng đáp án đã lưu nhưng là EXPIRED.
        expired_now = deadline_passed(timer->deadline_ms, now_ms());
        const char *status = expired_now ? "EXPIRED" : "SUBMITTED";
        int correct = 0;
        if (db_finalize_attempt(server->db, attempt_id, status, &correct) != DB_OK) {
            storage_error(client, "SUBMIT");
            return;
        }
        timer_remove(&server->timers, attempt_id);
        snprintf(attempt.status, sizeof(attempt.status), "%s", status);
        attempt.correct_count = correct;
        log_write("INFO", strcmp(status, "SUBMITTED") == 0 ? "ATTEMPT_SUBMITTED" : "ATTEMPT_EXPIRED",
                  "conn=%d user=%d attempt=%d correct=%d total=%d",
                  client->id, client->user_id, attempt_id, correct, attempt.question_count);
    }

    // Bài đã chốt từ trước: trả lại đúng dòng FINAL cũ, không chấm lại.
    char score[32];
    score_text(&attempt, score, sizeof(score));
    reply(client, "200 OK FINAL %d %s %s", attempt_id, attempt.status, score);
    if (expired_now) {
        reply(client, "EVENT RESULT %d EXPIRED %s", attempt_id, score);
    }
}

static void handle_attempt_list(server_t *server, client_t *client, int argc)
{
    if (argc != 1) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    attempt_record attempts[ATTEMPT_LIST_MAX];
    int count = 0;
    if (db_list_attempts(server->db, client->user_id, attempts, ATTEMPT_LIST_MAX, &count) != DB_OK) {
        storage_error(client, "ATTEMPT_LIST");
        return;
    }
    reply(client, "200 OK ATTEMPTS %d", count);
    for (int i = 0; i < count; i++) {
        char room[16] = "-";
        char score[32];
        if (attempts[i].room_id != 0) {
            snprintf(room, sizeof(room), "%d", attempts[i].room_id);
        }
        score_text(&attempts[i], score, sizeof(score));
        reply(client, "ATTEMPT %d %s %s %s %s", attempts[i].id, attempts[i].mode, room,
              attempts[i].status, score);
    }
}

static void handle_attempt_get(server_t *server, client_t *client, int argc, char **argv)
{
    int attempt_id = 0;
    if (argc != 2 || parse_positive(argv[1], &attempt_id) != 0) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    attempt_record attempt;
    if (load_own_attempt(server, client, "ATTEMPT_GET", attempt_id, &attempt)) {
        send_attempt_block(server, client, &attempt, now_ms());
    }
}

static void handle_result(server_t *server, client_t *client, int argc, char **argv)
{
    int attempt_id = 0;
    if (argc != 2 || parse_positive(argv[1], &attempt_id) != 0) {
        reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    attempt_record attempt;
    if (!load_own_attempt(server, client, "RESULT", attempt_id, &attempt)) {
        return;
    }
    if (strcmp(attempt.status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
        return;
    }
    if (strcmp(attempt.status, "ACTIVE") == 0 || !is_published(&attempt)) {
        reply(client, "409 CONFLICT RESULT_NOT_AVAILABLE");
        return;
    }
    reply(client, "200 OK RESULT %d %s %d/%d", attempt_id, attempt.status,
          attempt.correct_count, attempt.question_count);
}

// Khách nhận 401 cho lệnh cần đăng nhập, 400 cho lệnh không tồn tại.
// Các lệnh phòng sẽ có handler ở M3-M4.
static void reject_guest(client_t *client, const char *command)
{
    static const char *protected_commands[] = {
        "PRACTICE", "ANSWER", "SUBMIT", "ATTEMPT_LIST", "ATTEMPT_GET", "RESULT",
        "ROOM_CREATE", "ROOM_LIST", "ROOM_JOIN", "ROOM_LEAVE", "ROOM_START", "ROOM_RESULTS",
    };
    for (size_t i = 0; i < sizeof(protected_commands) / sizeof(protected_commands[0]); i++) {
        if (strcmp(command, protected_commands[i]) == 0) {
            reply(client, "401 UNAUTHORIZED AUTH_REQUIRED");
            log_write("WARN", "PERMISSION_DENIED", "conn=%d command=%s reason=AUTH_REQUIRED",
                      client->id, command);
            return;
        }
    }
    reply(client, "400 BAD_REQUEST UNKNOWN_COMMAND");
}

void handle_command(server_t *server, client_t *client, char *line)
{
    char *argv[MAX_TOKENS];
    int argc = split_tokens(line, argv, MAX_TOKENS);
    if (argc == 0) {
        return;   // dòng rỗng: bỏ qua
    }
    const char *command = argv[0];

    if (strcmp(command, "PING") == 0) {
        handle_ping(client, argc);
    } else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client, argc);
    } else if (strcmp(command, "REGISTER") == 0) {
        handle_register(server, client, argc, argv);
    } else if (strcmp(command, "LOGIN") == 0) {
        handle_login(server, client, argc, argv);
    } else if (strcmp(command, "LOGOUT") == 0) {
        handle_logout(client, argc);
    } else if (client->user_id == 0) {
        reject_guest(client, command);
    } else if (strcmp(command, "PRACTICE") == 0) {
        handle_practice(server, client, argc);
    } else if (strcmp(command, "ANSWER") == 0) {
        handle_answer(server, client, argc, argv);
    } else if (strcmp(command, "SUBMIT") == 0) {
        handle_submit(server, client, argc, argv);
    } else if (strcmp(command, "ATTEMPT_LIST") == 0) {
        handle_attempt_list(server, client, argc);
    } else if (strcmp(command, "ATTEMPT_GET") == 0) {
        handle_attempt_get(server, client, argc, argv);
    } else if (strcmp(command, "RESULT") == 0) {
        handle_result(server, client, argc, argv);
    } else {
        reply(client, "400 BAD_REQUEST UNKNOWN_COMMAND");
    }
}
