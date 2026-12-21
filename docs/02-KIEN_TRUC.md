# Đặc tả kiến trúc v3

## 1. Thành phần và luồng dữ liệu

```mermaid
flowchart LR
    C[Client CLI / poll stdin + socket] <-->|TCP / text theo dòng| N[Server / một luồng poll]
    N --> H[commands.c / tách lệnh + kiểm tra quyền]
    H --> A[auth.c / băm mật khẩu]
    H --> D[(Mảng trong server_t)]
    D --> S[storage.c / users.txt, attempts.txt, rooms.txt]
    N --> T[Kiểm tra hết giờ mỗi vòng poll]
    T --> D
    H --> L[log.c / file log văn bản]
```

Server chạy **một luồng duy nhất**. Luồng này sở hữu mọi socket, phiên đăng nhập và toàn bộ dữ liệu tài khoản/phòng/bài (mảng trong `server_t`), nên không cần mutex: hai lệnh không bao giờ chạy song song, ví dụ hai người cùng JOIN chỗ cuối cùng thì người được xử lý trước thắng.

`poll()` cho biết socket nào sẵn sàng; mọi socket đặt nonblocking để `recv`/`send`/`accept` không bao giờ làm cả server đứng chờ một client.

## 2. Cấu trúc mã nguồn

```text
quiz-online/
  Makefile
  include/quiz/
    common.h             # hằng số chung, line_buffer, hàm mạng nhỏ
    server.h             # client_t, user_t, attempt_t, room_t, server_t, reply
    commands.h  auth.h  storage.h  log.h  questions.h  attempts.h
  src/common/
    common.c             # set_nonblocking, send_all, now_ms, line_buffer
  src/server/
    main.c               # đọc tham số, nạp câu hỏi + dữ liệu, tạo listener, gọi server_run
    server.c             # vòng poll: accept, recv, send, đóng kết nối
    commands.c           # handle_command → handle_<lệnh>: tài khoản, bài làm, phòng, hết giờ
    storage.c            # đọc/ghi users.txt, attempts.txt, rooms.txt
    auth.c               # kiểm tra username/password, PBKDF2 có salt
    questions.c          # đọc file câu hỏi
    attempts.c           # quy tắc deadline/điểm (nhận now)
    log.c                # log_write: một dòng văn bản cho mỗi sự kiện
  src/client/
    client.c             # poll stdin + socket, chuyển tiếp byte hai chiều
  data/questions.sample.txt
  tests/unit/            # C: line_buffer, auth, storage, questions, attempts
  tests/integration/     # Python stdlib: client TCP, nhiều kết nối
  docs/
```

Mọi lệnh đi theo một luồng: `handle_command → handle_<lệnh>` kiểm tra tham số, quyền và trạng thái trên các mảng trong `server_t`, sửa mảng, gọi `save_data()` để ghi file, rồi `reply()`. PRACTICE, ROOM_CREATE và ROOM_JOIN dùng chung `user_busy` để bảo đảm mỗi người một hoạt động. Khi JOIN hoặc LEAVE, server gửi `EVENT ROOM_UPDATED` cho chủ phòng và các thành viên đang online.

## 3. Vòng lặp server

### Khởi động

1. Đọc `--host`, `--port`, `--data`, `--questions`, `--log`.
2. Tạo thư mục dữ liệu, mở file log, đọc file câu hỏi rồi đọc `users.txt`, `attempts.txt`, `rooms.txt`. Bài ACTIVE của lần chạy trước chuyển ABORTED vì deadline chỉ có trong RAM ([recovery](04-DU_LIEU.md#8-khởi-động-lại-và-mất-kết-nối)). Lỗi ở bước nào thì dừng.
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
    int closing;                         // 1: gửi nốt out rồi đóng (sau QUIT)
    int user_id;                         // 0: khách
} client_t;
```

### Nhận (xử lý truyền dòng)

- `recv` vào phần trống của `in`. `recv == 0` là client đóng, `recv < 0` với `EAGAIN` thì chờ vòng sau, lỗi khác thì đóng client.
- Sau mỗi lần nhận, `take_line` lấy lần lượt các dòng đã có `\n`, bỏ `\r` cuối, rồi gọi `handle_command`. Phần dòng chưa xong được dời về đầu bộ đệm.
- Bộ đệm đầy 512 byte mà vẫn chưa có `\n` thì trả `400 BAD_REQUEST LINE_TOO_LONG` và đóng client.
- Không dùng `strlen` trên dữ liệu vừa nhận vì dữ liệu socket không có `\0`; luôn dùng số byte `recv` trả về.

### Gửi

- `reply()` chỉ nối chuỗi vào `out` rồi quay về, không gọi `send` trực tiếp. Nhờ vậy handler không bao giờ bị chặn bởi một client đọc chậm.
- Khi `poll` báo POLLOUT, `write_client` gọi `send` với phần còn lại; `send` gửi được bao nhiêu thì dời phần còn lại về đầu `out`. `EAGAIN` thì chờ POLLOUT lần sau.
- Nếu thêm dữ liệu làm `out` vượt 256 KiB (client không chịu đọc), ghi log `SLOW_CLIENT`, bỏ phần chưa gửi và đóng client đó; dữ liệu bài thi vẫn còn trên server.
- Kết nối đang đóng (`closing`) không nhận thêm dữ liệu gửi và không còn giữ phiên đăng nhập.

## 5. Thời gian và hết giờ

- `now_ms()` đọc `CLOCK_MONOTONIC` để tính deadline; thời điểm ghi log dùng `CLOCK_REALTIME`.
- Hàm nghiệp vụ liên quan deadline nhận `now` qua tham số thay vì tự đọc đồng hồ, nên unit test truyền thời gian giả để kiểm tra đúng biên `deadline - 1`, `deadline`, `deadline + 1`.
- Deadline monotonic là trường `deadline_ms` của chính bài làm (`attempt_t`) và không được ghi ra file.
- `poll` timeout tối đa 1 giây và `check_deadlines` (trong `commands.c`) duyệt các bài ACTIVE sau mỗi vòng, nên bài được chốt trong khoảng 1 giây sau deadline mà không cần client gửi gì. Handler `ANSWER`/`SUBMIT` vẫn tự so `now` với deadline.

## 6. Mật khẩu và lưu trữ

- Băm mật khẩu bằng PBKDF2-HMAC-SHA256 của OpenSSL, salt 16 byte, 10000 vòng, chạy ngay trong luồng chính. Một lần băm mất vài mili giây nên không cần thread riêng.
- Dữ liệu nằm trong RAM; sau mỗi thay đổi `storage_save` ghi lại toàn bộ ba file text (ghi `.tmp` rồi `rename`). Định dạng file ở [đặc tả dữ liệu](04-DU_LIEU.md#3-định-dạng-file).
- Ghi file lỗi thì log `STORAGE_ERROR` và tiếp tục phục vụ; lần lưu thành công sau ghi bù toàn bộ.

## 7. Client CLI

```text
quiz_client <host> <port>
```

- Client chỉ **chuyển tiếp**: byte người dùng gõ được gửi nguyên văn lên server, byte server gửi về được in nguyên văn ra màn hình. Client không phân tích lệnh, không định dạng kết quả.
- Mọi xử lý nằm ở server: tên lệnh không phân biệt hoa thường (gõ `login alice 12345678` được), lệnh `HELP` trả danh sách lệnh.
- `poll` theo dõi cả stdin và socket: event như `RESULT` hay `ROOM_UPDATED` hiện ngay cả khi người dùng chưa gõ gì.
- Hết stdin (Ctrl+D hoặc hết pipe) thì gửi `\nQUIT\n` (dòng trống đầu kết thúc dòng cuối nếu thiếu `\n`) rồi chờ server đóng kết nối và thoát.

## 8. Dừng server

SIGINT/SIGTERM đặt cờ `stopping`; vòng lặp thoát, đóng mọi client và file log. Dữ liệu đã được ghi file sau mỗi thay đổi nên không cần lưu thêm. Bài đang thi được xử lý ở lần khởi động sau theo [spec dữ liệu](04-DU_LIEU.md).
