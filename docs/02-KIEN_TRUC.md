# Đặc tả kiến trúc v2

## 1. Thành phần và luồng dữ liệu

```mermaid
flowchart LR
    C[Client CLI / poll stdin + socket] <-->|TCP / text theo dòng| N[Server / một luồng poll]
    N --> H[commands.c / tách lệnh + kiểm tra quyền]
    H --> A[auth.c / băm mật khẩu]
    H --> D[(SQLite / db.c)]
    N --> T[Kiểm tra hết giờ mỗi vòng poll]
    T --> D
    H --> L[log.c / file log văn bản]
```

Server chạy **một luồng duy nhất**. Luồng này sở hữu mọi socket, phiên đăng nhập, trạng thái phòng/bài và kết nối SQLite, nên không cần mutex: hai lệnh không bao giờ chạy song song, ví dụ hai người cùng JOIN chỗ cuối cùng thì người được xử lý trước thắng.

`poll()` cho biết socket nào sẵn sàng; mọi socket đặt nonblocking để `recv`/`send`/`accept` không bao giờ làm cả server đứng chờ một client.

## 2. Cấu trúc mã nguồn

```text
quiz-online/
  Makefile
  include/quiz/
    common.h             # hằng số chung, line_buffer, hàm mạng nhỏ
    server.h             # client_t, server_t, reply/send_event
    commands.h  auth.h  db.h  log.h  questions.h  attempts.h
  src/common/
    common.c             # set_nonblocking, now_ms, line_buffer_append/take_line
  src/server/
    main.c               # đọc tham số, mở log + DB, tạo listener, gọi server_run
    server.c             # vòng poll: accept, recv, send, đóng kết nối, timer
    commands.c           # handle_command: tách token, gọi handle_<lệnh>
    auth.c               # kiểm tra username/password, PBKDF2 có salt
    db.c                 # mở SQLite, chọn câu hỏi không lặp, tạo bảng, transaction, các câu truy vấn
    questions.c          # đọc/kiểm tra file câu hỏi
    attempts.c           # quy tắc deadline/điểm (nhận now), bảng deadline trong RAM
    log.c                # log_write: một dòng văn bản cho mỗi sự kiện
  src/client/
    client.c             # poll stdin + socket, gửi dòng lệnh, in response/event
  data/questions.sample.txt
  tests/unit/            # C: line_buffer, auth, db
  tests/integration/     # Python stdlib: client TCP, nhiều kết nối
  docs/
```

Các mốc sau thêm handler vào `commands.c` và truy vấn vào `db.c`. Khi một file vượt khoảng 600 dòng, tách theo chức năng, ví dụ `room.c`, `attempt.c`.

## 3. Vòng lặp server

### Khởi động

1. Đọc `--host`, `--port`, `--db`, `--log`.
2. Mở file log, mở SQLite, tạo bảng nếu chưa có và chạy bước khôi phục sau restart. M2 cài bước 3 của [recovery](04-DU_LIEU.md#8-khởi-động-lại-và-mất-kết-nối) (practice ACTIVE thành ABORTED) vì bảng deadline trong RAM không còn sau restart; phần phòng làm ở M5.
3. `signal(SIGPIPE, SIG_IGN)` để `send` vào socket đã đóng trả lỗi thay vì giết server. SIGINT/SIGTERM chỉ đặt cờ `stopping`.
4. `socket`, `SO_REUSEADDR`, `bind`, `listen`, đặt listener nonblocking.

### Mỗi vòng lặp

```text
while (!stopping):
    fds[0] = listener (POLLIN)
    fds[i] = client i (POLLIN, thêm POLLOUT nếu out_len > 0)
    poll(fds, n, 1000 ms)              # tối đa 1 giây để kiểm tra hết giờ
    listener có POLLIN   → accept_clients()
    client có POLLIN     → read_client(): recv vào in[], lấy từng dòng → handle_command()
    client có POLLOUT    → write_client(): send phần còn lại của out[]
    client lỗi/EOF/QUIT  → close_client(): giải phóng phiên, đóng fd
    check_deadlines(now) → tự chốt bài/phòng hết giờ, gửi EVENT (M2/M4)
```

- `poll` trả `EINTR` (do Ctrl+C) thì quay lại đầu vòng để kiểm tra `stopping`.
- `accept` lặp tới khi gặp `EAGAIN`. Nếu đã đủ 128 client, gửi `503 BUSY LIMIT_EXCEEDED` rồi đóng kết nối mới.
- Lỗi của một client chỉ đóng client đó. Lỗi của listener thì dừng server.

## 4. Bộ đệm của mỗi client

```c
typedef struct {
    int fd;                              // -1: ô trống
    char peer[32];                       // "ip:port" để ghi log
    line_buffer in;                      // dữ liệu nhận chưa đủ dòng
    char *out; size_t out_len;           // dữ liệu chờ gửi (cấp phát 256 KiB)
    int user_id;                         // 0: khách
    char username[33];
    int closing;                         // 1: gửi nốt out rồi đóng (sau QUIT)
} client_t;
```

### Nhận (xử lý truyền dòng)

- `recv` vào phần trống của `in`. `recv == 0` là client đóng, `recv < 0` với `EAGAIN` thì chờ vòng sau, lỗi khác thì đóng client.
- Sau mỗi lần nhận, `take_line` lấy lần lượt các dòng đã có `\n`, bỏ `\r` cuối, rồi gọi `handle_command`. Phần dòng chưa xong được dời về đầu bộ đệm.
- Bộ đệm đầy 512 byte mà vẫn chưa có `\n` thì trả `400 BAD_REQUEST LINE_TOO_LONG` và đóng client.
- Không dùng `strlen` trên dữ liệu vừa nhận vì dữ liệu socket không có `\0`; luôn dùng số byte `recv` trả về.

### Gửi

- `reply()` và `send_event()` chỉ nối chuỗi vào `out` rồi quay về, không gọi `send` trực tiếp. Nhờ vậy handler không bao giờ bị chặn bởi một client đọc chậm.
- Khi `poll` báo POLLOUT, `write_client` gọi `send` với phần còn lại; `send` gửi được bao nhiêu thì dời phần còn lại về đầu `out`. `EAGAIN` thì chờ POLLOUT lần sau.
- Nếu thêm dữ liệu làm `out` vượt 256 KiB (client không chịu đọc), ghi log `SLOW_CLIENT` và đóng client đó; dữ liệu bài thi vẫn còn trong DB.

## 5. Thời gian và hết giờ

- `now_ms()` đọc `CLOCK_MONOTONIC` để tính deadline; thời điểm hiển thị/lưu DB dùng `CLOCK_REALTIME`.
- Hàm nghiệp vụ liên quan deadline nhận `now` qua tham số thay vì tự đọc đồng hồ, nên unit test truyền thời gian giả để kiểm tra đúng biên `deadline - 1`, `deadline`, `deadline + 1`.
- Deadline monotonic của mỗi bài ACTIVE nằm trong `server_t.timers` (mảng tối đa 2048 phần tử `{attempt_id, user_id, deadline_ms}`). Thêm vào bảng sau khi transaction tạo bài commit, xóa khỏi bảng sau khi bài được chốt. DB lưu `started_at_ms`/`ends_at_ms` bằng giờ thực chỉ để xem lại lịch sử.
- `poll` timeout tối đa 1 giây và `check_deadlines` chạy sau mỗi vòng, nên bài/phòng được chốt trong khoảng 1 giây sau deadline mà không cần client gửi gì. Handler `ANSWER`/`SUBMIT` vẫn tự so `now` với deadline, không chỉ dựa vào timer.

## 6. Mật khẩu và SQLite

- Băm mật khẩu bằng PBKDF2-HMAC-SHA256 của OpenSSL, salt 16 byte, 10000 vòng, chạy ngay trong luồng chính. Một lần băm mất vài mili giây nên không cần thread riêng.
- SQLite dùng prepared statement và bind tham số; `busy_timeout` 1000 ms. Lỗi DB trả `500 SERVER_ERROR STORAGE_ERROR`, không báo thành công giả.
- Thao tác sửa nhiều bảng (START, SUBMIT, hết giờ phòng) nằm trong `BEGIN ... COMMIT`; lỗi thì `ROLLBACK`.

## 7. Client CLI

```text
quiz_client <host> <port>
```

- Client là "bộ chuyển dòng": người dùng gõ đúng lệnh giao thức (ví dụ `login alice 12345678`, `room_join 12`), client đổi từ đầu sang chữ hoa, thêm `\n` rồi gửi. Lệnh `help` in danh sách lệnh, không gửi lên server.
- `poll` theo dõi cả stdin và socket: event `EXAM_STARTED` hay `RESULT` hiện ngay cả khi người dùng chưa gõ gì.
- Dùng `line_buffer` và đếm đủ số dòng trong khối phản hồi trước khi hiện dấu nhắc hoặc gửi lệnh tiếp theo. Event không kết thúc lệnh đang chờ.
- Trên terminal, in mã bài, thời gian còn lại lúc nhận đề, mã câu, bốn lựa chọn A–D, lựa chọn đã lưu và điểm bằng tiếng Việt. Dùng mã câu khi gõ `answer`. Khi chạy qua pipe, giữ nguyên các dòng giao thức để dùng với script.
- Hết stdin (EOF, ví dụ khi chạy bằng pipe) thì gửi `QUIT`. Server đóng kết nối thì báo "Server closed connection" và thoát.

## 8. Dừng server

SIGINT/SIGTERM đặt cờ `stopping`; vòng lặp thoát, đóng mọi client, đóng SQLite và file log. Bài đang thi được xử lý ở lần khởi động sau theo [spec dữ liệu](04-DU_LIEU.md).
