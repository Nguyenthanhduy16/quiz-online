// Xử lý từng lệnh của giao thức text: tách token rồi gọi handle_<lệnh> tương ứng.
#include "quiz/commands.h"
#include "quiz/auth.h"
#include "quiz/db.h"
#include "quiz/log.h"

#include <string.h>

#define MAX_TOKENS 8

// Các lệnh sẽ cài ở M2-M4. Hiện tại khách nhận AUTH_REQUIRED, người đã đăng nhập
// nhận UNKNOWN_COMMAND.
static const char *planned_commands[] = {
    "PRACTICE", "ROOM_CREATE", "ROOM_LIST", "ROOM_JOIN", "ROOM_LEAVE", "ROOM_START",
    "ANSWER", "SUBMIT", "ATTEMPT_LIST", "ATTEMPT_GET", "RESULT", "ROOM_RESULTS",
};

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

static int is_planned_command(const char *command)
{
    for (size_t i = 0; i < sizeof(planned_commands) / sizeof(planned_commands[0]); i++) {
        if (strcmp(command, planned_commands[i]) == 0) {
            return 1;
        }
    }
    return 0;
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
    } else if (is_planned_command(command) && client->user_id == 0) {
        reply(client, "401 UNAUTHORIZED AUTH_REQUIRED");
        log_write("WARN", "PERMISSION_DENIED", "conn=%d command=%s reason=AUTH_REQUIRED",
                  client->id, command);
    } else {
        reply(client, "400 BAD_REQUEST UNKNOWN_COMMAND");
    }
}
