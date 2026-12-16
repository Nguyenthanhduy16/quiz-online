// Trạng thái của server và từng client, dùng chung giữa server.c và commands.c.
#ifndef QUIZ_SERVER_H
#define QUIZ_SERVER_H

#include "quiz/attempts.h"
#include "quiz/common.h"

#include <signal.h>
#include <sqlite3.h>

#define MAX_CLIENTS 128
#define OUT_MAX (256 * 1024)    // bộ đệm gửi tối đa của một client

typedef struct {
    int fd;                 // -1: ô trống
    int id;                 // số thứ tự kết nối, dùng khi ghi log
    char peer[32];          // "ip:port"
    line_buffer in;         // dữ liệu đã nhận nhưng chưa đủ dòng
    char *out;              // dữ liệu chờ gửi (cấp phát OUT_MAX byte)
    size_t out_len;
    int closing;            // 1: gửi nốt out rồi đóng
    int overflow;           // 1: out bị đầy, client đọc quá chậm
    int user_id;            // 0: chưa đăng nhập
    char username[33];
} client_t;

typedef struct {
    sqlite3 *db;
    client_t clients[MAX_CLIENTS];
    int next_client_id;
    timer_list timers;      // deadline monotonic của các bài ACTIVE
} server_t;

void server_init(server_t *server, sqlite3 *db);

// Chạy vòng lặp poll cho tới khi *stopping khác 0. Trả về 0 nếu dừng bình thường.
int server_run(server_t *server, int listener, volatile sig_atomic_t *stopping);

// Thêm một dòng (tự thêm '\n') vào bộ đệm gửi của client. Không gọi send() trực tiếp.
void reply(client_t *client, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

// Tìm client đang đăng nhập bằng user_id, NULL nếu tài khoản đang offline.
client_t *find_user_client(server_t *server, int user_id);

#endif
