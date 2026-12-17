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
    int rows_left;       // số dòng còn lại trong khối ATTEMPT hoặc ATTEMPTS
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

static const char *attempt_status(const char *status)
{
    if (strcmp(status, "ACTIVE") == 0) {
        return "Đang làm";
    }
    if (strcmp(status, "SUBMITTED") == 0) {
        return "Đã nộp";
    }
    if (strcmp(status, "EXPIRED") == 0) {
        return "Hết giờ";
    }
    if (strcmp(status, "ABORTED") == 0) {
        return "Đã hủy";
    }
    return status;
}

// Tách phần văn bản theo dấu | để giữ khoảng trắng trong câu hỏi và lựa chọn.
static int print_question(const char *line)
{
    char id[11], saved;
    int offset = 0;
    if (sscanf(line, "Q %10[0-9] %c %n", id, &saved, &offset) != 2) {
        return 0;
    }
    char text[SERVER_LINE_MAX];
    strcpy(text, line + offset);
    char *fields[5] = {text};
    for (int i = 1; i < 5; i++) {
        char *bar = strchr(fields[i - 1], '|');
        if (bar == NULL) {
            return 0;
        }
        *bar = '\0';
        fields[i] = bar + 1;
    }
    printf("\nCâu %s", id);
    if (saved != '-') {
        printf(" [đã chọn %c]", saved);
    }
    printf("  %s\n", fields[0]);
    for (int i = 1; i <= 4; i++) {
        printf("  %c. %s\n", 'A' + i - 1, fields[i]);
    }
    return 1;
}

static void print_practice_line(const char *line)
{
    char id[11], question[11], status[16], score[24], choice;
    int seconds, count;
    if (strncmp(line, "Q ", 2) == 0 && print_question(line)) {
        return;
    }
    if (sscanf(line, "200 OK ATTEMPT %10[0-9] %15s %9d %3d", id, status, &seconds, &count) == 4) {
        printf("Bài %s · %s · %d câu", id, attempt_status(status), count);
        if (strcmp(status, "ACTIVE") == 0) {
            printf(" · Còn %02d:%02d\n", seconds / 60, seconds % 60);
            printf("Trả lời bằng answer %s <mã câu> <A|B|C|D|-> · Nộp bằng submit %s", id, id);
        }
        putchar('\n');
    } else if (sscanf(line, "200 OK SAVED %10[0-9] %10[0-9] %c", id, question, &choice) == 3) {
        printf("Bài %s · Câu %s · ", id, question);
        if (choice == '-') {
            puts("Đã bỏ chọn");
        } else {
            printf("Đã lưu %c\n", choice);
        }
    } else if (sscanf(line, "200 OK ATTEMPTS %3d", &count) == 1) {
        printf("Số bài đã tìm thấy: %d\n", count);
    } else if (sscanf(line, "ATTEMPT %10[0-9] PRACTICE - %15s %23s", id, status, score) == 3 ||
               sscanf(line, "200 OK FINAL %10[0-9] %15s %23s", id, status, score) == 3 ||
               sscanf(line, "200 OK RESULT %10[0-9] %15s %23s", id, status, score) == 3 ||
               sscanf(line, "EVENT RESULT %10[0-9] %15s %23s", id, status, score) == 3) {
        printf("Bài %s · %s", id, attempt_status(status));
        if (strcmp(score, "PENDING") == 0) {
            printf(" · Chờ công bố điểm");
        } else if (strcmp(score, "-") != 0) {
            printf(" · Đúng %s câu", score);
        }
        putchar('\n');
    } else {
        puts(line);
    }
}

// In một dòng nhận từ server. Nếu dấu nhắc đang hiện thì xuống dòng trước.
static void print_server_line(client_state *state, const char *line)
{
    if (state->at_prompt) {
        putchar('\n');
        state->at_prompt = 0;
    }
    if (state->interactive) {
        print_practice_line(line);
    } else {
        puts(line);
    }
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
        // Header và các dòng dữ liệu có thể đến trong nhiều lần recv().
        if (state->rows_left > 0) {
            state->rows_left--;
        } else if (is_response(line)) {
            int count = 0;
            if (sscanf(line, "200 OK ATTEMPTS %3d", &count) == 1 ||
                sscanf(line, "200 OK ATTEMPT %*s %*s %*s %3d", &count) == 1) {
                state->rows_left = count;
            }
        } else {
            continue;   // event không thay thế phản hồi đang chờ
        }
        state->waiting = state->rows_left > 0;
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
        printf("Đã kết nối tới %s:%s. Gõ help để xem lệnh.\n", argv[1], argv[2]);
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
