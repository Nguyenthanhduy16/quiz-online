// Vòng lặp chính của server: một luồng, dùng poll() theo dõi listener và mọi client.
#include "quiz/server.h"
#include "quiz/commands.h"
#include "quiz/db.h"
#include "quiz/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define POLL_TIMEOUT_MS 1000    // thức dậy ít nhất mỗi giây để kiểm tra hết giờ

void server_init(server_t *server, sqlite3 *db)
{
    memset(server, 0, sizeof(*server));
    server->db = db;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        server->clients[i].fd = -1;
    }
}

void reply(client_t *client, const char *format, ...)
{
    char line[SERVER_LINE_MAX];
    va_list args;
    va_start(args, format);
    int len = vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
    if (len < 0) {
        return;
    }
    if (len > (int)sizeof(line) - 2) {
        len = (int)sizeof(line) - 2;
    }
    line[len++] = '\n';

    if (client->out_len + (size_t)len > OUT_MAX) {
        client->overflow = 1;   // client không chịu đọc; vòng lặp sẽ đóng nó
        return;
    }
    memcpy(client->out + client->out_len, line, (size_t)len);
    client->out_len += (size_t)len;
}

client_t *find_user_client(server_t *server, int user_id)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        client_t *client = &server->clients[i];
        if (client->fd >= 0 && client->user_id == user_id) {
            return client;
        }
    }
    return NULL;
}

static client_t *find_free_slot(server_t *server)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (server->clients[i].fd < 0) {
            return &server->clients[i];
        }
    }
    return NULL;
}

// Nhận mọi kết nối đang chờ (listener là nonblocking nên dừng khi gặp EAGAIN).
static void accept_clients(server_t *server, int listener)
{
    for (;;) {
        struct sockaddr_in address;
        socklen_t address_len = sizeof(address);
        int fd = accept(listener, (struct sockaddr *)&address, &address_len);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                log_write("WARN", "ACCEPT_ERROR", "errno=%d", errno);
            }
            return;
        }

        client_t *client = find_free_slot(server);
        char *out = client == NULL ? NULL : malloc(OUT_MAX);
        if (client == NULL || out == NULL || set_nonblocking(fd) < 0) {
            static const char busy[] = "503 BUSY LIMIT_EXCEEDED\n";
            send(fd, busy, sizeof(busy) - 1, 0);   // cố gửi, lỗi cũng bỏ qua
            close(fd);
            free(out);
            log_write("WARN", "CONNECT_REJECTED", "reason=LIMIT_EXCEEDED");
            continue;
        }

        memset(client, 0, sizeof(*client));
        client->fd = fd;
        client->id = ++server->next_client_id;
        client->out = out;
        line_buffer_init(&client->in, REQUEST_LINE_MAX);
        snprintf(client->peer, sizeof(client->peer), "%s:%d",
                 inet_ntoa(address.sin_addr), ntohs(address.sin_port));
        log_write("INFO", "CONNECT", "conn=%d peer=%s", client->id, client->peer);
    }
}

static void close_client(client_t *client, const char *reason)
{
    int is_error = strcmp(reason, "CLOSED") != 0;
    log_write(is_error ? "WARN" : "INFO", "DISCONNECT", "conn=%d peer=%s user=%d reason=%s",
              client->id, client->peer, client->user_id, reason);
    close(client->fd);
    free(client->out);
    client->fd = -1;
    client->out = NULL;
    client->user_id = 0;   // đóng kết nối là giải phóng phiên đăng nhập
}

// Đọc dữ liệu mới, tách thành từng dòng và xử lý. Trả về 0 nếu có lỗi socket.
static int read_client(server_t *server, client_t *client)
{
    line_buffer *in = &client->in;
    ssize_t received = recv(client->fd, in->data + in->len, sizeof(in->data) - in->len, 0);
    if (received < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }
    if (received == 0) {
        client->closing = 1;   // client đã đóng: gửi nốt phần còn lại rồi đóng
        return 1;
    }
    in->len += (size_t)received;

    char line[REQUEST_LINE_MAX];
    while (!client->closing) {
        int result = line_buffer_take(in, line, sizeof(line));
        if (result == 0) {
            break;             // phần còn lại chưa đủ một dòng
        }
        if (result < 0) {
            reply(client, "400 BAD_REQUEST LINE_TOO_LONG");
            log_write("WARN", "BAD_LINE", "conn=%d reason=LINE_TOO_LONG", client->id);
            client->closing = 1;
            break;
        }
        handle_command(server, client, line);
    }
    return 1;
}

// Gửi phần đang chờ trong out; send() có thể chỉ gửi được một phần.
static int write_client(client_t *client)
{
    ssize_t sent = send(client->fd, client->out, client->out_len, 0);
    if (sent < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }
    memmove(client->out, client->out + sent, client->out_len - (size_t)sent);
    client->out_len -= (size_t)sent;
    return 1;
}

static void check_deadlines(server_t *server, int64_t now)
{
    // Duyệt ngược vì timer_remove đưa phần tử cuối vào chỗ vừa xóa.
    for (int i = server->timers.count - 1; i >= 0; i--) {
        attempt_timer timer = server->timers.items[i];
        if (!deadline_passed(timer.deadline_ms, now)) {
            continue;
        }

        int correct = 0;
        if (db_finalize_attempt(server->db, timer.attempt_id, "EXPIRED", &correct) != DB_OK) {
            log_write("WARN", "STORAGE_ERROR", "user=%d attempt=%d stage=EXPIRE",
                      timer.user_id, timer.attempt_id);
            continue;   // giữ timer để thử lại ở vòng sau
        }
        timer_remove(&server->timers, timer.attempt_id);
        log_write("INFO", "ATTEMPT_EXPIRED", "user=%d attempt=%d correct=%d total=%d",
                  timer.user_id, timer.attempt_id, correct, PRACTICE_QUESTION_COUNT);

        client_t *client = find_user_client(server, timer.user_id);
        if (client != NULL && !client->closing) {
            reply(client, "EVENT RESULT %d EXPIRED %d/%d",
                  timer.attempt_id, correct, PRACTICE_QUESTION_COUNT);
        }
    }
}

int server_run(server_t *server, int listener, volatile sig_atomic_t *stopping)
{
    struct pollfd fds[MAX_CLIENTS + 1];
    int slot_of[MAX_CLIENTS + 1];   // fds[k] ứng với server->clients[slot_of[k]]
    int result = 0;

    while (!*stopping) {
        // 1. Dựng danh sách fd cần theo dõi.
        int count = 0;
        fds[count].fd = listener;
        fds[count].events = POLLIN;
        count++;
        for (int i = 0; i < MAX_CLIENTS; i++) {
            client_t *client = &server->clients[i];
            if (client->fd < 0) {
                continue;
            }
            fds[count].fd = client->fd;
            fds[count].events = client->closing ? 0 : POLLIN;
            if (client->out_len > 0) {
                fds[count].events |= POLLOUT;
            }
            slot_of[count] = i;
            count++;
        }

        // 2. Chờ tới khi có socket sẵn sàng hoặc hết 1 giây.
        int ready = poll(fds, (nfds_t)count, POLL_TIMEOUT_MS);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;      // bị Ctrl+C: quay lại kiểm tra *stopping
            }
            perror("poll");
            result = -1;
            break;
        }

        // 3. Đọc/ghi các client đã sẵn sàng.
        for (int k = 1; k < count; k++) {
            client_t *client = &server->clients[slot_of[k]];
            short events = fds[k].revents;
            if (client->fd < 0 || events == 0) {
                continue;
            }
            int ok = 1;
            if (events & (POLLERR | POLLNVAL)) {
                ok = 0;
            } else if (events & (POLLIN | POLLHUP)) {
                ok = client->closing ? 0 : read_client(server, client);
            }
            if (ok && (events & POLLOUT)) {
                ok = write_client(client);
            }
            if (!ok) {
                close_client(client, "SOCKET_ERROR");
            }
        }

        // 4. Chấm cả khi poll hết thời gian chờ và không có client gửi lệnh.
        check_deadlines(server, now_ms());

        // 5. Đóng client đọc quá chậm hoặc đã gửi xong trước khi đóng.
        for (int i = 0; i < MAX_CLIENTS; i++) {
            client_t *client = &server->clients[i];
            if (client->fd >= 0 && client->overflow) {
                close_client(client, "SLOW_CLIENT");
            } else if (client->fd >= 0 && client->closing && client->out_len == 0) {
                close_client(client, "CLOSED");
            }
        }

        // 6. Nhận kết nối mới.
        if (fds[0].revents & (POLLERR | POLLNVAL)) {
            log_write("WARN", "LISTENER_ERROR", NULL);
            result = -1;
            break;
        }
        if (fds[0].revents & POLLIN) {
            accept_clients(server, listener);
        }
    }

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (server->clients[i].fd >= 0) {
            close_client(&server->clients[i], "CLOSED");
        }
    }
    return result;
}
