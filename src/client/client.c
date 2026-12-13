// Client CLI: đọc lệnh từ bàn phím, gửi lên server, in response và event.
// Chạy: ./bin/quiz_client <host> <port>
// Dùng poll() theo dõi cả bàn phím và socket để event (ví dụ đề thi) hiện ngay
// cả khi người dùng chưa gõ gì.
#include "quiz/common.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static const char *HELP =
    "Commands (type them as shown, the first word may be lowercase):\n"
    "  register <username> <password>    login <username> <password>\n"
    "  logout    ping    quit    help\n"
    "  practice | room_create <count> <seconds> | room_list | room_join <id>\n"
    "  room_leave <id> | room_start <id> | answer <attempt> <question> <A|B|C|D|->\n"
    "  submit <attempt> | attempt_list | attempt_get <attempt> | result <attempt>\n"
    "  room_results <id>";

typedef struct {
    int sock;
    int interactive;     // 1 nếu chạy trên terminal: hiện dấu nhắc "> "
    int at_prompt;       // 1 nếu dấu nhắc đang hiện trên màn hình
    int waiting;         // 1 nếu đã gửi lệnh và đang chờ response
    int stdin_eof;
    int quit_sent;
    line_buffer keyboard;
    line_buffer server;
} client_state;

static int connect_server(const char *host, const char *port_text)
{
    char *end;
    long port = strtol(port_text, &end, 10);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    if (end == port_text || *end != '\0' || port < 1 || port > 65535 ||
        inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "Usage: quiz_client <IPv4 host> <port>\n");
        return -1;
    }

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0 || connect(sock, (struct sockaddr *)&address, sizeof(address)) < 0) {
        fprintf(stderr, "Could not connect to %s:%s\n", host, port_text);
        if (sock >= 0) {
            close(sock);
        }
        return -1;
    }
    return sock;
}

// In một dòng nhận từ server. Nếu dấu nhắc đang hiện thì xuống dòng trước.
static void print_server_line(client_state *state, const char *line)
{
    if (state->at_prompt) {
        putchar('\n');
        state->at_prompt = 0;
    }
    puts(line);
    fflush(stdout);
}

// Response luôn bắt đầu bằng mã 3 chữ số, ví dụ "200 OK ...".
static int is_response(const char *line)
{
    return isdigit((unsigned char)line[0]) && isdigit((unsigned char)line[1]) &&
           isdigit((unsigned char)line[2]) && line[3] == ' ';
}

static int send_line(client_state *state, const char *line)
{
    char message[REQUEST_LINE_MAX + 1];
    int len = snprintf(message, sizeof(message), "%s\n", line);
    if (len < 0 || len >= (int)sizeof(message) ||
        send_all(state->sock, message, (size_t)len) < 0) {
        fprintf(stderr, "Could not send command\n");
        return -1;
    }
    state->waiting = 1;
    return 0;
}

// Xử lý một dòng người dùng gõ. Trả về -1 nếu gặp lỗi gửi.
static int handle_user_line(client_state *state, char *line)
{
    state->at_prompt = 0;
    while (*line == ' ' || *line == '\t') {
        line++;
    }
    if (*line == '\0') {
        return 0;
    }
    if (strcmp(line, "help") == 0) {
        puts(HELP);
        fflush(stdout);
        return 0;
    }
    // Đổi từ đầu tiên (tên lệnh) sang chữ hoa, giữ nguyên tham số.
    for (char *p = line; *p != '\0' && *p != ' ' && *p != '\t'; p++) {
        *p = (char)toupper((unsigned char)*p);
    }
    if (strncmp(line, "QUIT", 4) == 0 && (line[4] == '\0' || line[4] == ' ')) {
        state->quit_sent = 1;
    }
    return send_line(state, line);
}

// Đọc dữ liệu từ server và in từng dòng. Trả về 0 khi server đóng kết nối.
static int read_server(client_state *state)
{
    line_buffer *buffer = &state->server;
    ssize_t received = recv(state->sock, buffer->data + buffer->len,
                            sizeof(buffer->data) - buffer->len, 0);
    if (received < 0) {
        return errno == EINTR ? 1 : 0;
    }
    if (received == 0) {
        return 0;
    }
    buffer->len += (size_t)received;

    char line[SERVER_LINE_MAX];
    int result;
    while ((result = line_buffer_take(buffer, line, sizeof(line))) != 0) {
        if (result < 0) {
            print_server_line(state, "(line from server too long, skipped)");
            continue;
        }
        print_server_line(state, line);
        if (is_response(line)) {
            state->waiting = 0;
        }
    }
    return 1;
}

static void read_keyboard(client_state *state)
{
    line_buffer *buffer = &state->keyboard;
    ssize_t received = read(STDIN_FILENO, buffer->data + buffer->len,
                            sizeof(buffer->data) - buffer->len);
    if (received < 0) {
        if (errno != EINTR) {
            state->stdin_eof = 1;
        }
        return;
    }
    if (received == 0) {
        state->stdin_eof = 1;
        // Dòng cuối không có '\n' (ví dụ khi chạy bằng pipe) vẫn được xử lý.
        if (buffer->len > 0) {
            line_buffer_append(buffer, "\n", 1);
        }
        return;
    }
    buffer->len += (size_t)received;
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <IPv4 host> <port>\n", argv[0]);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);

    client_state state;
    memset(&state, 0, sizeof(state));
    state.sock = connect_server(argv[1], argv[2]);
    if (state.sock < 0) {
        return 1;
    }
    state.interactive = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
    line_buffer_init(&state.keyboard, REQUEST_LINE_MAX);
    line_buffer_init(&state.server, SERVER_LINE_MAX);
    if (state.interactive) {
        printf("Connected to %s:%s. Type help for commands.\n", argv[1], argv[2]);
    }

    int exit_code = 0;
    for (;;) {
        // Chỉ gửi lệnh tiếp theo khi đã nhận response của lệnh trước.
        if (!state.waiting) {
            char line[REQUEST_LINE_MAX];
            int result = line_buffer_take(&state.keyboard, line, sizeof(line));
            if (result < 0) {
                fprintf(stderr, "Command too long (max %d characters)\n", REQUEST_LINE_MAX - 1);
                continue;
            }
            if (result > 0) {
                if (handle_user_line(&state, line) < 0) {
                    exit_code = 1;
                    break;
                }
                continue;
            }
            if (state.stdin_eof && !state.quit_sent) {
                // Hết input (Ctrl+D hoặc hết pipe): báo server rồi chờ server đóng.
                state.quit_sent = 1;
                if (send_line(&state, "QUIT") < 0) {
                    exit_code = 1;
                    break;
                }
                continue;
            }
            if (state.interactive && !state.at_prompt && !state.stdin_eof && !state.quit_sent) {
                printf("> ");
                fflush(stdout);
                state.at_prompt = 1;
            }
        }

        struct pollfd fds[2];
        fds[0].fd = state.sock;
        fds[0].events = POLLIN;
        fds[1].fd = (state.waiting || state.stdin_eof) ? -1 : STDIN_FILENO;   // -1: poll bỏ qua
        fds[1].events = POLLIN;
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll");
            exit_code = 1;
            break;
        }

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            if (!read_server(&state)) {
                if (!state.quit_sent) {
                    print_server_line(&state, "Server closed connection");
                    exit_code = 1;
                }
                break;
            }
        }
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            read_keyboard(&state);
        }
    }
    close(state.sock);
    return exit_code;
}
