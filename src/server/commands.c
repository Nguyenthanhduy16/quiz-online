// Xử lý từng lệnh của giao thức text: tách token rồi gọi handle_<lệnh> tương ứng.
// Dữ liệu nằm trong mảng của server_t; sau mỗi thay đổi gọi save_data() để ghi file.
#include "quiz/commands.h"
#include "quiz/attempts.h"
#include "quiz/auth.h"
#include "quiz/log.h"
#include "quiz/storage.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOKENS 8

static const char *HELP_LINES[] = {
    "REGISTER <username> <password>    LOGIN <username> <password>",
    "LOGOUT    PING    QUIT    HELP",
    "PRACTICE    ANSWER <attempt> <question> <A|B|C|D|->    SUBMIT <attempt>",
    "ATTEMPT_LIST    ATTEMPT_GET <attempt>    RESULT <attempt>",
    "ROOM_CREATE <questions> <seconds>    ROOM_LIST    ROOM_JOIN <room>    ROOM_LEAVE <room>",
    "ROOM_START <room>    ROOM_RESULTS <room>",
};

// Mọi lệnh: số từ (tính cả tên lệnh) và có cần đăng nhập không.
// handle_command kiểm tra hai điều này trước, nên các handler không phải kiểm tra lại.
typedef struct {
    const char *name;
    int argc;
    int need_login;
} command_info;

static const command_info COMMANDS[] = {
    {"PING", 1, 0},         {"QUIT", 1, 0},        {"HELP", 1, 0},
    {"REGISTER", 3, 0},     {"LOGIN", 3, 0},       {"LOGOUT", 1, 1},
    {"PRACTICE", 1, 1},     {"ANSWER", 4, 1},      {"SUBMIT", 2, 1},
    {"ATTEMPT_LIST", 1, 1}, {"ATTEMPT_GET", 2, 1}, {"RESULT", 2, 1},
    {"ROOM_CREATE", 3, 1},  {"ROOM_LIST", 1, 1},   {"ROOM_JOIN", 2, 1},
    {"ROOM_LEAVE", 2, 1},   {"ROOM_START", 2, 1},  {"ROOM_RESULTS", 2, 1},
};

#define COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))

// ---------------------------------------------------------------------------
// Hàm tiện ích
// ---------------------------------------------------------------------------

static const command_info *find_command(const char *name)
{
    for (int i = 0; i < COUNT(COMMANDS); i++) {
        if (strcmp(name, COMMANDS[i].name) == 0) {
            return &COMMANDS[i];
        }
    }
    return NULL;
}

// Đổi chuỗi thành số nguyên dương: chỉ chữ số, không có số 0 ở đầu, tối đa INT_MAX.
// Trả về 0 nếu không hợp lệ (ID trong giao thức luôn >= 1).
static int parse_id(const char *text)
{
    if (!isdigit((unsigned char)text[0]) || text[0] == '0' || strlen(text) > 10) {
        return 0;
    }
    char *end;
    long long value = strtoll(text, &end, 10);
    if (*end != '\0' || value > INT_MAX) {
        return 0;
    }
    return (int)value;
}

static void bad_request(client_t *client)
{
    reply(client, "400 BAD_REQUEST INVALID_ARGUMENT");
}

// Trả lỗi cho client và ghi log WARN, ví dụ "LOGIN conn=1 user=0 result=INVALID_CREDENTIALS".
static void fail(client_t *client, const char *event, const char *error)
{
    reply(client, "%s", error);
    log_write("WARN", event, "conn=%d user=%d result=%s", client->id, client->user_id,
              strrchr(error, ' ') + 1);
}

// Như fail() nhưng cho lệnh phòng: log thêm lệnh và mã phòng để truy vết.
// Lỗi 403 ghi thành PERMISSION_DENIED giống các lệnh bài làm.
static void fail_room(client_t *client, const char *command, int room_id, const char *error)
{
    const char *event = strncmp(error, "403", 3) == 0 ? "PERMISSION_DENIED" : command;
    reply(client, "%s", error);
    log_write("WARN", event, "conn=%d user=%d command=%s room=%d result=%s", client->id,
              client->user_id, command, room_id, strrchr(error, ' ') + 1);
}

// Ghi dữ liệu ra file. Nếu lỗi thì dữ liệu vẫn còn trong RAM và được ghi lại
// ở lần lưu sau (mỗi lần lưu viết lại toàn bộ file).
static void save_data(server_t *server)
{
    if (storage_save(server) != 0) {
        log_write("WARN", "STORAGE_ERROR", "dir=%s", server->data_dir);
    }
}

// Trả về user_id (>= 1) hoặc 0 nếu không có.
static int find_user(server_t *server, const char *username)
{
    for (int i = 0; i < server->user_count; i++) {
        if (strcmp(server->users[i].username, username) == 0) {
            return i + 1;
        }
    }
    return 0;
}

static const question_record *find_question(server_t *server, int question_id)
{
    for (int i = 0; i < server->question_count; i++) {
        if (server->questions[i].id == question_id) {
            return &server->questions[i];
        }
    }
    return NULL;
}

// Vị trí của user_id trong danh sách thí sinh của phòng, -1 nếu không có.
static int member_index(const room_t *room, int user_id)
{
    for (int i = 0; i < room->member_count; i++) {
        if (room->members[i] == user_id) {
            return i;
        }
    }
    return -1;
}

// Mỗi người chỉ có một hoạt động: một bài đang làm, hoặc một phòng chưa kết thúc
// (là chủ phòng hoặc thí sinh).
static int user_busy(server_t *server, int user_id)
{
    for (int i = 0; i < server->attempt_count; i++) {
        const attempt_t *a = &server->attempts[i];
        if (a->user_id == user_id && strcmp(a->status, "ACTIVE") == 0) {
            return 1;
        }
    }
    for (int i = 0; i < server->room_count; i++) {
        const room_t *r = &server->rooms[i];
        if (strcmp(r->state, "FINISHED") != 0 &&
            (r->owner_id == user_id || member_index(r, user_id) >= 0)) {
            return 1;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Kết nối và tài khoản: HELP, QUIT, REGISTER, LOGIN, LOGOUT
// ---------------------------------------------------------------------------

static void handle_help(client_t *client)
{
    reply(client, "200 OK HELP %d", COUNT(HELP_LINES));
    for (int i = 0; i < COUNT(HELP_LINES); i++) {
        reply(client, "%s", HELP_LINES[i]);
    }
}

static void handle_quit(client_t *client)
{
    reply(client, "200 OK BYE");
    client->closing = 1;   // server.c đóng kết nối sau khi gửi xong
}

static void handle_register(server_t *server, client_t *client, char **argv)
{
    if (client->user_id != 0) {
        reply(client, "409 CONFLICT ALREADY_LOGGED_IN");
        return;
    }
    const char *username = argv[1];
    const char *password = argv[2];
    if (!valid_username(username) || !valid_password(password)) {
        fail(client, "REGISTER", "400 BAD_REQUEST INVALID_ARGUMENT");
        return;
    }
    if (find_user(server, username) != 0) {
        fail(client, "REGISTER", "409 CONFLICT USERNAME_TAKEN");
        return;
    }
    if (server->user_count == MAX_USERS) {
        fail(client, "REGISTER", "503 BUSY LIMIT_EXCEEDED");
        return;
    }

    user_t *user = &server->users[server->user_count];
    if (make_salt(user->salt) != 0 ||
        hash_password(password, user->salt, PASSWORD_ITERATIONS, user->hash) != 0) {
        fail(client, "REGISTER", "500 SERVER_ERROR INTERNAL_ERROR");
        return;
    }
    strcpy(user->username, username);
    int user_id = ++server->user_count;
    save_data(server);
    reply(client, "200 OK REGISTERED %d", user_id);
    log_write("INFO", "REGISTER", "conn=%d user=%d username=%s result=OK",
              client->id, user_id, username);
}

static void handle_login(server_t *server, client_t *client, char **argv)
{
    if (client->user_id != 0) {
        reply(client, "409 CONFLICT ALREADY_LOGGED_IN");
        return;
    }
    // Sai username hay sai mật khẩu đều trả cùng một lỗi.
    int user_id = find_user(server, argv[1]);
    if (user_id == 0 || !verify_password(argv[2], server->users[user_id - 1].salt,
                                         PASSWORD_ITERATIONS, server->users[user_id - 1].hash)) {
        fail(client, "LOGIN", "401 UNAUTHORIZED INVALID_CREDENTIALS");
        return;
    }
    const user_t *user = &server->users[user_id - 1];
    // Mỗi tài khoản chỉ có một phiên: từ chối nếu đang đăng nhập ở kết nối khác.
    if (find_user_client(server, user_id) != NULL) {
        fail(client, "LOGIN", "409 CONFLICT SESSION_EXISTS");
        return;
    }
    client->user_id = user_id;
    reply(client, "200 OK LOGGED_IN %d %s", user_id, user->username);
    log_write("INFO", "LOGIN", "conn=%d user=%d username=%s result=OK",
              client->id, user_id, user->username);
}

static void handle_logout(client_t *client)
{
    log_write("INFO", "LOGOUT", "conn=%d user=%d result=OK", client->id, client->user_id);
    client->user_id = 0;
    reply(client, "200 OK LOGGED_OUT");
}

// ---------------------------------------------------------------------------
// Bài làm: PRACTICE, ANSWER, SUBMIT, ATTEMPT_LIST, ATTEMPT_GET, RESULT
// ---------------------------------------------------------------------------

// Chọn count câu khác nhau, ngẫu nhiên. Người gọi bảo đảm count <= số câu trong ngân hàng.
static void pick_questions(server_t *server, int *ids, int count)
{
    int i = 0;
    while (i < count) {
        int id = server->questions[rand() % server->question_count].id;
        int k = 0;
        while (k < i && ids[k] != id) {
            k++;
        }
        if (k == i) {   // chưa chọn câu này
            ids[i++] = id;
        }
    }
}

// Thêm một bài ACTIVE với đề ids và hạn deadline_ms. Trả về attempt_id.
// Người gọi kiểm tra trước mảng attempts còn chỗ.
static int add_attempt(server_t *server, int user_id, int room_id, const int *ids, int count,
                       int64_t deadline_ms)
{
    attempt_t *attempt = &server->attempts[server->attempt_count];
    memset(attempt, 0, sizeof(*attempt));
    attempt->user_id = user_id;
    attempt->room_id = room_id;
    strcpy(attempt->status, "ACTIVE");
    attempt->question_count = count;
    memcpy(attempt->question_ids, ids, (size_t)count * sizeof(ids[0]));
    memset(attempt->answers, '-', (size_t)count);
    attempt->correct = -1;
    attempt->deadline_ms = deadline_ms;
    return ++server->attempt_count;
}

// Lấy bài theo ID và kiểm tra bài thuộc người đang đăng nhập.
// Trả về NULL (đã trả lỗi cho client) nếu ID sai, không có bài hoặc bài của người khác.
static attempt_t *find_own_attempt(server_t *server, client_t *client, const char *command,
                                   int attempt_id)
{
    if (attempt_id == 0) {
        bad_request(client);
        return NULL;
    }
    if (attempt_id > server->attempt_count) {
        reply(client, "404 NOT_FOUND ATTEMPT_NOT_FOUND");
        return NULL;
    }
    attempt_t *attempt = &server->attempts[attempt_id - 1];
    if (attempt->user_id != client->user_id) {
        reply(client, "403 FORBIDDEN NOT_OWNER");
        log_write("WARN", "PERMISSION_DENIED", "conn=%d user=%d command=%s attempt=%d reason=NOT_OWNER",
                  client->id, client->user_id, command, attempt_id);
        return NULL;
    }
    return attempt;
}

// Bài luyện tập công bố điểm ngay khi chốt; bài phòng chỉ khi phòng đã FINISHED.
static int score_published(server_t *server, const attempt_t *attempt)
{
    return attempt->room_id == 0 || strcmp(server->rooms[attempt->room_id - 1].state, "FINISHED") == 0;
}

// Điểm dạng "7/10", "PENDING" hoặc "-".
static void score_text(server_t *server, const attempt_t *attempt, char *out, size_t size)
{
    format_score(out, size, attempt->status, attempt->correct, attempt->question_count,
                 score_published(server, attempt));
}

// N dòng Q của bài, kèm đáp án đã lưu. Không gửi đáp án đúng.
static void send_questions(server_t *server, client_t *client, const attempt_t *attempt)
{
    for (int i = 0; i < attempt->question_count; i++) {
        const question_record *q = find_question(server, attempt->question_ids[i]);
        if (q == NULL) {
            // Câu đã bị xóa khỏi file câu hỏi sau khi tạo bài.
            reply(client, "Q %d %c (deleted)|-|-|-|-", attempt->question_ids[i], attempt->answers[i]);
        } else {
            reply(client, "Q %d %c %s|%s|%s|%s|%s", q->id, attempt->answers[i], q->text,
                  q->options[0], q->options[1], q->options[2], q->options[3]);
        }
    }
}

// Khối bài làm: "200 OK ATTEMPT <id> <status> <remaining_sec> <N>" + N dòng Q.
static void send_attempt_block(server_t *server, client_t *client, int attempt_id, int64_t now)
{
    const attempt_t *attempt = &server->attempts[attempt_id - 1];
    int remaining = 0;
    if (strcmp(attempt->status, "ACTIVE") == 0) {
        remaining = remaining_sec(attempt->deadline_ms, now);
    }
    reply(client, "200 OK ATTEMPT %d %s %d %d", attempt_id, attempt->status, remaining,
          attempt->question_count);
    send_questions(server, client, attempt);
}

// Chấm bằng các đáp án đã lưu rồi chuyển bài sang status (SUBMITTED hoặc EXPIRED).
// Người gọi tự gọi save_data() sau đó.
static void finalize_attempt(server_t *server, attempt_t *attempt, const char *status)
{
    attempt->correct = 0;
    for (int i = 0; i < attempt->question_count; i++) {
        const question_record *q = find_question(server, attempt->question_ids[i]);
        if (q != NULL && attempt->answers[i] == q->correct) {
            attempt->correct++;
        }
    }
    strcpy(attempt->status, status);
}

// Hết giờ phòng: chấm các bài còn ACTIVE, chuyển phòng FINISHED, ghi file xong mới công bố.
// Bài đã nộp sớm giữ nguyên điểm và cũng nhận EVENT RESULT.
static void finish_room(server_t *server, int room_id)
{
    room_t *room = &server->rooms[room_id - 1];
    for (int i = 0; i < server->attempt_count; i++) {
        attempt_t *attempt = &server->attempts[i];
        if (attempt->room_id == room_id && strcmp(attempt->status, "ACTIVE") == 0) {
            finalize_attempt(server, attempt, "EXPIRED");
            log_write("INFO", "ATTEMPT_EXPIRED", "user=%d attempt=%d correct=%d total=%d",
                      attempt->user_id, i + 1, attempt->correct, attempt->question_count);
        }
    }
    strcpy(room->state, "FINISHED");
    save_data(server);
    log_write("INFO", "ROOM_FINISHED", "room=%d", room_id);

    for (int i = 0; i < server->attempt_count; i++) {
        const attempt_t *attempt = &server->attempts[i];
        client_t *client = find_user_client(server, attempt->user_id);
        if (attempt->room_id == room_id && client != NULL) {
            char score[32];
            score_text(server, attempt, score, sizeof(score));
            reply(client, "EVENT RESULT %d %s %s", i + 1, attempt->status, score);
        }
    }
    client_t *owner = find_user_client(server, room->owner_id);
    if (owner != NULL) {
        reply(owner, "EVENT ROOM_FINISHED %d", room_id);
    }
    for (int i = 0; i < room->member_count; i++) {
        client_t *member = find_user_client(server, room->members[i]);
        if (member != NULL) {
            reply(member, "EVENT ROOM_FINISHED %d", room_id);
        }
    }
}

void check_deadlines(server_t *server, int64_t now)
{
    for (int i = 0; i < server->attempt_count; i++) {
        attempt_t *attempt = &server->attempts[i];
        // Bài phòng được chấm cùng cả phòng trong finish_room.
        if (attempt->room_id != 0 || strcmp(attempt->status, "ACTIVE") != 0 ||
            !deadline_passed(attempt->deadline_ms, now)) {
            continue;
        }
        finalize_attempt(server, attempt, "EXPIRED");
        save_data(server);
        log_write("INFO", "ATTEMPT_EXPIRED", "user=%d attempt=%d correct=%d total=%d",
                  attempt->user_id, i + 1, attempt->correct, attempt->question_count);

        client_t *client = find_user_client(server, attempt->user_id);
        if (client != NULL) {
            char score[32];
            score_text(server, attempt, score, sizeof(score));
            reply(client, "EVENT RESULT %d EXPIRED %s", i + 1, score);
        }
    }
    for (int i = 0; i < server->room_count; i++) {
        room_t *room = &server->rooms[i];
        if (strcmp(room->state, "RUNNING") == 0 && deadline_passed(room->deadline_ms, now)) {
            finish_room(server, i + 1);
        }
    }
}

static void handle_practice(server_t *server, client_t *client)
{
    if (server->question_count < PRACTICE_QUESTION_COUNT) {
        fail(client, "PRACTICE_STARTED", "409 CONFLICT QUESTION_BANK_INSUFFICIENT");
        return;
    }
    if (user_busy(server, client->user_id)) {
        fail(client, "PRACTICE_STARTED", "409 CONFLICT ACTIVITY_CONFLICT");
        return;
    }
    if (server->attempt_count == MAX_ATTEMPTS) {
        fail(client, "PRACTICE_STARTED", "503 BUSY LIMIT_EXCEEDED");
        return;
    }

    int64_t now = now_ms();
    int ids[PRACTICE_QUESTION_COUNT];
    pick_questions(server, ids, PRACTICE_QUESTION_COUNT);
    int attempt_id = add_attempt(server, client->user_id, 0, ids, PRACTICE_QUESTION_COUNT,
                                 now + (int64_t)PRACTICE_DURATION_SEC * 1000);
    save_data(server);

    log_write("INFO", "PRACTICE_STARTED", "conn=%d user=%d attempt=%d questions=%d duration=%d",
              client->id, client->user_id, attempt_id, PRACTICE_QUESTION_COUNT,
              PRACTICE_DURATION_SEC);
    send_attempt_block(server, client, attempt_id, now);
}

static void handle_answer(server_t *server, client_t *client, char **argv)
{
    int attempt_id = parse_id(argv[1]);
    int question_id = parse_id(argv[2]);
    char choice = argv[3][0];
    if (attempt_id == 0 || question_id == 0 || strlen(argv[3]) != 1 ||
        strchr("ABCD-", choice) == NULL) {
        bad_request(client);
        return;
    }

    attempt_t *attempt = find_own_attempt(server, client, "ANSWER", attempt_id);
    if (attempt == NULL) {
        return;
    }
    if (strcmp(attempt->status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
        return;
    }
    if (strcmp(attempt->status, "ACTIVE") != 0) {
        reply(client, "409 CONFLICT ATTEMPT_FINALIZED");
        return;
    }
    if (deadline_passed(attempt->deadline_ms, now_ms())) {
        reply(client, "409 CONFLICT DEADLINE_EXCEEDED");
        return;
    }

    for (int i = 0; i < attempt->question_count; i++) {
        if (attempt->question_ids[i] == question_id) {
            attempt->answers[i] = choice;
            save_data(server);
            reply(client, "200 OK SAVED %d %d %c", attempt_id, question_id, choice);
            return;
        }
    }
    bad_request(client);   // câu không thuộc bài
}

static void handle_submit(server_t *server, client_t *client, char **argv)
{
    int attempt_id = parse_id(argv[1]);
    attempt_t *attempt = find_own_attempt(server, client, "SUBMIT", attempt_id);
    if (attempt == NULL) {
        return;
    }
    if (strcmp(attempt->status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
        return;
    }

    int expired_now = 0;
    if (strcmp(attempt->status, "ACTIVE") == 0) {
        // Tới deadline rồi mới nộp: vẫn chấm bằng đáp án đã lưu nhưng là EXPIRED.
        expired_now = deadline_passed(attempt->deadline_ms, now_ms());
        finalize_attempt(server, attempt, expired_now ? "EXPIRED" : "SUBMITTED");
        save_data(server);
        log_write("INFO", expired_now ? "ATTEMPT_EXPIRED" : "ATTEMPT_SUBMITTED",
                  "conn=%d user=%d attempt=%d correct=%d total=%d",
                  client->id, client->user_id, attempt_id, attempt->correct,
                  attempt->question_count);
    }

    // Bài đã chốt từ trước: trả lại đúng dòng FINAL cũ, không chấm lại.
    // Bài phòng trả PENDING; điểm được công bố khi cả phòng hết giờ.
    char score[32];
    score_text(server, attempt, score, sizeof(score));
    reply(client, "200 OK FINAL %d %s %s", attempt_id, attempt->status, score);
    if (expired_now && attempt->room_id == 0) {
        reply(client, "EVENT RESULT %d EXPIRED %s", attempt_id, score);
    }
}

static void handle_attempt_list(server_t *server, client_t *client)
{
    int count = 0;
    for (int i = 0; i < server->attempt_count; i++) {
        if (server->attempts[i].user_id == client->user_id) {
            count++;
        }
    }
    reply(client, "200 OK ATTEMPTS %d", count);
    for (int i = server->attempt_count - 1; i >= 0; i--) {   // bài mới nhất trước
        const attempt_t *a = &server->attempts[i];
        if (a->user_id != client->user_id) {
            continue;
        }
        char score[32];
        score_text(server, a, score, sizeof(score));
        if (a->room_id == 0) {
            reply(client, "ATTEMPT %d PRACTICE - %s %s", i + 1, a->status, score);
        } else {
            reply(client, "ATTEMPT %d ROOM %d %s %s", i + 1, a->room_id, a->status, score);
        }
    }
}

static void handle_attempt_get(server_t *server, client_t *client, char **argv)
{
    int attempt_id = parse_id(argv[1]);
    if (find_own_attempt(server, client, "ATTEMPT_GET", attempt_id) != NULL) {
        send_attempt_block(server, client, attempt_id, now_ms());
    }
}

static void handle_result(server_t *server, client_t *client, char **argv)
{
    int attempt_id = parse_id(argv[1]);
    attempt_t *attempt = find_own_attempt(server, client, "RESULT", attempt_id);
    if (attempt == NULL) {
        return;
    }
    if (strcmp(attempt->status, "ABORTED") == 0) {
        reply(client, "409 CONFLICT ATTEMPT_ABORTED");
    } else if (strcmp(attempt->status, "ACTIVE") == 0 || !score_published(server, attempt)) {
        reply(client, "409 CONFLICT RESULT_NOT_AVAILABLE");
    } else {
        reply(client, "200 OK RESULT %d %s %d/%d", attempt_id, attempt->status,
              attempt->correct, attempt->question_count);
    }
}

// ---------------------------------------------------------------------------
// Phòng thi: ROOM_CREATE, ROOM_LIST, ROOM_JOIN, ROOM_LEAVE, ROOM_START, ROOM_RESULTS
// ---------------------------------------------------------------------------

// Trả về phòng theo ID, NULL (đã trả lỗi) nếu ID sai hoặc không có phòng.
static room_t *find_room(server_t *server, client_t *client, const char *command, int room_id)
{
    if (room_id == 0) {
        bad_request(client);
        return NULL;
    }
    if (room_id > server->room_count) {
        fail_room(client, command, room_id, "404 NOT_FOUND ROOM_NOT_FOUND");
        return NULL;
    }
    return &server->rooms[room_id - 1];
}

// Báo trạng thái và số thí sinh mới cho chủ phòng và mọi thí sinh đang online.
static void notify_room(server_t *server, int room_id)
{
    const room_t *room = &server->rooms[room_id - 1];
    client_t *owner = find_user_client(server, room->owner_id);
    if (owner != NULL) {
        reply(owner, "EVENT ROOM_UPDATED %d %s %d", room_id, room->state, room->member_count);
    }
    for (int i = 0; i < room->member_count; i++) {
        client_t *member = find_user_client(server, room->members[i]);
        if (member != NULL) {
            reply(member, "EVENT ROOM_UPDATED %d %s %d", room_id, room->state, room->member_count);
        }
    }
}

static void handle_room_create(server_t *server, client_t *client, char **argv)
{
    int questions = parse_id(argv[1]);
    int seconds = parse_id(argv[2]);
    if (questions == 0 || questions > ROOM_QUESTION_MAX || seconds < ROOM_MIN_DURATION_SEC ||
        seconds > ROOM_MAX_DURATION_SEC) {
        bad_request(client);
        return;
    }
    if (user_busy(server, client->user_id)) {
        fail(client, "ROOM_CREATE", "409 CONFLICT ACTIVITY_CONFLICT");
        return;
    }
    if (server->question_count < questions) {
        fail(client, "ROOM_CREATE", "409 CONFLICT QUESTION_BANK_INSUFFICIENT");
        return;
    }
    if (server->room_count == MAX_ROOMS) {
        fail(client, "ROOM_CREATE", "503 BUSY LIMIT_EXCEEDED");
        return;
    }

    room_t *room = &server->rooms[server->room_count];
    memset(room, 0, sizeof(*room));
    room->owner_id = client->user_id;
    strcpy(room->state, "WAITING");
    room->question_count = questions;
    room->duration_sec = seconds;
    int room_id = ++server->room_count;
    save_data(server);
    reply(client, "200 OK ROOM %d", room_id);
    log_write("INFO", "ROOM_CREATED", "user=%d room=%d questions=%d duration=%d",
              client->user_id, room_id, questions, seconds);
}

static void handle_room_list(server_t *server, client_t *client)
{
    reply(client, "200 OK ROOMS %d", server->room_count);
    for (int i = server->room_count - 1; i >= 0; i--) {   // phòng mới nhất trước
        const room_t *r = &server->rooms[i];
        reply(client, "ROOM %d %s %s %d %d %d", i + 1, server->users[r->owner_id - 1].username,
              r->state, r->question_count, r->duration_sec, r->member_count);
    }
}

static void handle_room_join(server_t *server, client_t *client, char **argv)
{
    int room_id = parse_id(argv[1]);
    room_t *room = find_room(server, client, "ROOM_JOIN", room_id);
    if (room == NULL) {
        return;
    }
    if (strcmp(room->state, "WAITING") != 0) {
        fail_room(client, "ROOM_JOIN", room_id, "409 CONFLICT ROOM_NOT_WAITING");
        return;
    }
    if (member_index(room, client->user_id) >= 0) {
        reply(client, "200 OK JOINED %d %d", room_id, room->member_count);   // JOIN lặp lại
        return;
    }
    if (user_busy(server, client->user_id)) {
        fail_room(client, "ROOM_JOIN", room_id, "409 CONFLICT ACTIVITY_CONFLICT");
        return;
    }
    if (room->member_count == ROOM_CAPACITY) {
        fail_room(client, "ROOM_JOIN", room_id, "409 CONFLICT ROOM_FULL");
        return;
    }

    room->members[room->member_count++] = client->user_id;
    save_data(server);
    reply(client, "200 OK JOINED %d %d", room_id, room->member_count);
    log_write("INFO", "ROOM_JOINED", "user=%d room=%d members=%d",
              client->user_id, room_id, room->member_count);
    notify_room(server, room_id);
}

static void handle_room_leave(server_t *server, client_t *client, char **argv)
{
    int room_id = parse_id(argv[1]);
    room_t *room = find_room(server, client, "ROOM_LEAVE", room_id);
    if (room == NULL) {
        return;
    }
    if (strcmp(room->state, "WAITING") != 0) {
        fail_room(client, "ROOM_LEAVE", room_id, "409 CONFLICT ROOM_NOT_WAITING");
        return;
    }
    int index = member_index(room, client->user_id);
    if (index < 0) {
        fail_room(client, "ROOM_LEAVE", room_id, "403 FORBIDDEN NOT_MEMBER");
        return;
    }

    room->members[index] = room->members[--room->member_count];   // đưa người cuối vào chỗ trống
    save_data(server);
    reply(client, "200 OK LEFT %d", room_id);
    log_write("INFO", "ROOM_LEFT", "user=%d room=%d members=%d",
              client->user_id, room_id, room->member_count);
    notify_room(server, room_id);
}

// Chốt danh sách và đề: mọi thí sinh (kể cả người offline) có cùng đề và cùng deadline.
// Ghi file một lần rồi mới trả STARTED và phát đề cho thí sinh đang online.
static void start_room(server_t *server, client_t *client, int room_id)
{
    room_t *room = &server->rooms[room_id - 1];
    int ids[ROOM_QUESTION_MAX];
    pick_questions(server, ids, room->question_count);
    room->deadline_ms = now_ms() + (int64_t)room->duration_sec * 1000;
    strcpy(room->state, "RUNNING");
    int first_id = server->attempt_count + 1;
    for (int i = 0; i < room->member_count; i++) {
        add_attempt(server, room->members[i], room_id, ids, room->question_count, room->deadline_ms);
    }
    save_data(server);
    reply(client, "200 OK STARTED %d %d", room_id, room->duration_sec);
    log_write("INFO", "ROOM_STARTED", "user=%d room=%d members=%d questions=%d duration=%d",
              client->user_id, room_id, room->member_count, room->question_count,
              room->duration_sec);

    // Thí sinh offline lấy lại bài sau khi đăng nhập bằng ATTEMPT_LIST/ATTEMPT_GET.
    for (int i = 0; i < room->member_count; i++) {
        client_t *member = find_user_client(server, room->members[i]);
        if (member != NULL) {
            const attempt_t *attempt = &server->attempts[first_id + i - 1];
            reply(member, "EVENT EXAM_STARTED %d %d ACTIVE %d %d", room_id, first_id + i,
                  room->duration_sec, attempt->question_count);
            send_questions(server, member, attempt);
        }
    }
}

static void handle_room_start(server_t *server, client_t *client, char **argv)
{
    int room_id = parse_id(argv[1]);
    room_t *room = find_room(server, client, "ROOM_START", room_id);
    if (room == NULL) {
        return;
    }
    if (room->owner_id != client->user_id) {
        fail_room(client, "ROOM_START", room_id, "403 FORBIDDEN NOT_OWNER");
    } else if (strcmp(room->state, "WAITING") != 0) {
        fail_room(client, "ROOM_START", room_id, "409 CONFLICT ROOM_NOT_WAITING");
    } else if (room->member_count == 0) {
        fail_room(client, "ROOM_START", room_id, "409 CONFLICT ROOM_EMPTY");
    } else if (server->question_count < room->question_count) {
        fail_room(client, "ROOM_START", room_id, "409 CONFLICT QUESTION_BANK_INSUFFICIENT");
    } else if (server->attempt_count + room->member_count > MAX_ATTEMPTS) {
        fail_room(client, "ROOM_START", room_id, "503 BUSY LIMIT_EXCEEDED");
    } else {
        start_room(server, client, room_id);
    }
}

// Chủ phòng xem bảng điểm sau khi phòng kết thúc, sắp theo username.
static void handle_room_results(server_t *server, client_t *client, char **argv)
{
    int room_id = parse_id(argv[1]);
    room_t *room = find_room(server, client, "ROOM_RESULTS", room_id);
    if (room == NULL) {
        return;
    }
    if (room->owner_id != client->user_id) {
        fail_room(client, "ROOM_RESULTS", room_id, "403 FORBIDDEN NOT_OWNER");
        return;
    }
    if (strcmp(room->state, "FINISHED") != 0) {
        fail_room(client, "ROOM_RESULTS", room_id, "409 CONFLICT ROOM_NOT_FINISHED");
        return;
    }

    // Gom các bài của phòng, chèn vào đúng chỗ theo username (phòng tối đa 32 bài).
    int list[ROOM_CAPACITY];
    int count = 0;
    for (int i = 0; i < server->attempt_count && count < ROOM_CAPACITY; i++) {
        if (server->attempts[i].room_id != room_id) {
            continue;
        }
        const char *name = server->users[server->attempts[i].user_id - 1].username;
        int k = count;
        while (k > 0 &&
               strcmp(server->users[server->attempts[list[k - 1]].user_id - 1].username, name) > 0) {
            list[k] = list[k - 1];
            k--;
        }
        list[k] = i;
        count++;
    }

    reply(client, "200 OK RESULTS %d %d", room_id, count);
    for (int k = 0; k < count; k++) {
        const attempt_t *a = &server->attempts[list[k]];
        char score[32];
        score_text(server, a, score, sizeof(score));
        reply(client, "R %s %s %s", server->users[a->user_id - 1].username, a->status, score);
    }
}

// ---------------------------------------------------------------------------

void handle_command(server_t *server, client_t *client, char *line)
{
    // Tách dòng thành các từ. Server chỉ có một luồng nên dùng strtok là an toàn.
    // argc đếm mọi từ; chỉ MAX_TOKENS từ đầu được lưu (dòng có từ thừa sẽ sai số tham số).
    char *argv[MAX_TOKENS];
    int argc = 0;
    for (char *token = strtok(line, " \t"); token != NULL; token = strtok(NULL, " \t")) {
        if (argc < MAX_TOKENS) {
            argv[argc] = token;
        }
        argc++;
    }
    if (argc == 0) {
        return;   // dòng rỗng: bỏ qua
    }

    // Tên lệnh không phân biệt hoa thường.
    char *command = argv[0];
    for (char *p = command; *p != '\0'; p++) {
        *p = (char)toupper((unsigned char)*p);
    }

    const command_info *info = find_command(command);
    if (info == NULL) {
        reply(client, "400 BAD_REQUEST UNKNOWN_COMMAND");
        return;
    }
    if (argc != info->argc) {
        bad_request(client);
        return;
    }
    if (info->need_login && client->user_id == 0) {
        reply(client, "401 UNAUTHORIZED AUTH_REQUIRED");
        log_write("WARN", "PERMISSION_DENIED", "conn=%d command=%s reason=AUTH_REQUIRED",
                  client->id, command);
        return;
    }

    if (strcmp(command, "PING") == 0) {
        reply(client, "200 OK PONG");
    } else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client);
    } else if (strcmp(command, "HELP") == 0) {
        handle_help(client);
    } else if (strcmp(command, "REGISTER") == 0) {
        handle_register(server, client, argv);
    } else if (strcmp(command, "LOGIN") == 0) {
        handle_login(server, client, argv);
    } else if (strcmp(command, "LOGOUT") == 0) {
        handle_logout(client);
    } else if (strcmp(command, "PRACTICE") == 0) {
        handle_practice(server, client);
    } else if (strcmp(command, "ANSWER") == 0) {
        handle_answer(server, client, argv);
    } else if (strcmp(command, "SUBMIT") == 0) {
        handle_submit(server, client, argv);
    } else if (strcmp(command, "ATTEMPT_LIST") == 0) {
        handle_attempt_list(server, client);
    } else if (strcmp(command, "ATTEMPT_GET") == 0) {
        handle_attempt_get(server, client, argv);
    } else if (strcmp(command, "RESULT") == 0) {
        handle_result(server, client, argv);
    } else if (strcmp(command, "ROOM_CREATE") == 0) {
        handle_room_create(server, client, argv);
    } else if (strcmp(command, "ROOM_LIST") == 0) {
        handle_room_list(server, client);
    } else if (strcmp(command, "ROOM_JOIN") == 0) {
        handle_room_join(server, client, argv);
    } else if (strcmp(command, "ROOM_LEAVE") == 0) {
        handle_room_leave(server, client, argv);
    } else if (strcmp(command, "ROOM_START") == 0) {
        handle_room_start(server, client, argv);
    } else if (strcmp(command, "ROOM_RESULTS") == 0) {
        handle_room_results(server, client, argv);
    } else {
        reply(client, "400 BAD_REQUEST UNKNOWN_COMMAND");
    }
}
