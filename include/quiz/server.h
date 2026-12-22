// Trạng thái của server: kết nối, tài khoản, bài làm và phòng thi.
// Mọi dữ liệu nằm trong RAM; storage.c ghi chúng ra file text sau mỗi thay đổi.
#ifndef QUIZ_SERVER_H
#define QUIZ_SERVER_H

#include "quiz/auth.h"
#include "quiz/common.h"
#include "quiz/questions.h"

#include <signal.h>

#define MAX_CLIENTS 128
#define OUT_MAX (256 * 1024)       // bộ đệm gửi tối đa của một client
#define MAX_USERS 1000
#define MAX_ATTEMPTS 5000
#define MAX_ROOMS 500
#define ROOM_CAPACITY 32
#define ROOM_QUESTION_MAX 50       // số câu tối đa của một phòng, cũng là của một bài

typedef struct {
    int fd;                 // -1: ô trống
    int id;                 // số thứ tự kết nối, dùng khi ghi log
    char peer[32];          // "ip:port"
    line_buffer in;         // dữ liệu đã nhận nhưng chưa đủ dòng
    char *out;              // dữ liệu chờ gửi (cấp phát OUT_MAX byte)
    size_t out_len;
    int closing;            // 1: gửi nốt out rồi đóng
    int user_id;            // 0: chưa đăng nhập
} client_t;

// ID của user, bài làm và phòng bằng vị trí trong mảng + 1 (không bao giờ xóa).
typedef struct {
    char username[33];
    unsigned char salt[SALT_LEN];
    unsigned char hash[HASH_LEN];
} user_t;

typedef struct {
    int user_id;
    int room_id;                                // 0: bài luyện tập
    char status[10];                            // ACTIVE, SUBMITTED, EXPIRED, ABORTED
    int question_count;
    int question_ids[ROOM_QUESTION_MAX];
    char answers[ROOM_QUESTION_MAX + 1];        // 'A'..'D' hoặc '-' cho từng câu
    int correct;                                // -1: chưa chấm
    int64_t deadline_ms;                        // chỉ có trong RAM (đồng hồ monotonic)
} attempt_t;

typedef struct {
    int owner_id;
    char state[9];                              // WAITING, RUNNING, FINISHED
    int question_count;
    int duration_sec;
    int member_count;
    int members[ROOM_CAPACITY];
    int64_t deadline_ms;                        // chỉ có trong RAM, khi RUNNING (đồng hồ monotonic)
} room_t;

typedef struct {
    client_t clients[MAX_CLIENTS];
    int next_client_id;
    const char *data_dir;   // thư mục chứa users.txt, attempts.txt, rooms.txt

    question_record *questions;   // ngân hàng câu hỏi đọc từ file lúc khởi động
    int question_count;
    user_t users[MAX_USERS];
    int user_count;
    attempt_t attempts[MAX_ATTEMPTS];
    int attempt_count;
    room_t rooms[MAX_ROOMS];
    int room_count;
} server_t;

void server_init(server_t *server);

// Chạy vòng lặp poll cho tới khi *stopping khác 0. Trả về 0 nếu dừng bình thường.
int server_run(server_t *server, int listener, volatile sig_atomic_t *stopping);

// Thêm một dòng (tự thêm '\n') vào bộ đệm gửi của client. Không gọi send() trực tiếp.
void reply(client_t *client, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

// Tìm client đang đăng nhập bằng user_id, NULL nếu tài khoản đang offline.
client_t *find_user_client(server_t *server, int user_id);

#endif
