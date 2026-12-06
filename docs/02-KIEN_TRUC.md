# Đặc tả kiến trúc v1

## 1. Thành phần và luồng dữ liệu

```mermaid
flowchart LR
    C[Client CLI C / poll socket + stdin] <-->|TCP / frame JSON| N[Server / poll nonblocking]
    N --> P[Framing + validate + router]
    P --> A[Auth / session / quyền]
    P --> R[Room / attempt / grading]
    N --> T[Timer monotonic]
    T --> R
    A <-->|job + completion pipe| W[2 worker hash mật khẩu]
    A --> D[(SQLite)]
    R --> D
    P --> L[Log JSON Lines]
```

Một luồng chính sở hữu socket, session, room, attempt, deadline và kết nối SQLite. Worker chỉ nhận input cần hash/verify và trả kết quả; không sửa state thi, không truy cập socket/DB. Không dùng mô hình mỗi client một luồng cho bản v1.

`poll()` là API chờ độ sẵn sàng I/O; socket nonblocking bảo đảm thao tác sau khi sẵn sàng không chặn vòng lặp. Nonblocking và cơ chế asynchronous I/O hoàn chỉnh là hai khái niệm khác nhau.

## 2. Cấu trúc mã nguồn dự kiến

```text
quiz-online/
  Makefile
  include/quiz/           # hằng số, kiểu chung, giao diện module
  src/common/
    frame.c              # encode header, parser tăng dần, queue gửi
    protocol.c           # envelope JSON, validate kiểu/range
    time_util.c          # clock interface cho production và test
  src/server/
    main.c               # config, startup/recovery, shutdown
    event_loop.c         # poll, accept, read/write, fairness, timer
    connection.c         # vòng đời connection và buffer
    router.c             # op -> handler, session/quyền
    auth.c               # register/login/logout, session map
    auth_workers.c       # job queue, pthread, completion pipe
    room.c               # create/list/join/leave/start
    attempt.c            # practice, answer, submit, deadline
    grading.c            # tính correct_count từ snapshot
    repository.c         # prepared statements, transaction SQLite
    question_bank.c      # validate/import seed, chọn đề
    audit_log.c          # log có cấu trúc và loại bỏ bí mật
  src/client/
    main.c
    cli.c                # command, prompt, thông báo, termios
    client_state.c       # pending request, hoạt động, đáp án, countdown
    transport.c          # poll stdin/socket, frame, heartbeat
  migrations/001_init.sql
  data/questions.sample.json
  tests/unit/            # C: frame, validate, grading, deadline
  tests/integration/     # Python stdlib: client giao thức và nhiều kết nối
  scripts/               # reset dữ liệu demo trong thư mục tạm, chạy demo
  docs/
```

Đây là cấu trúc mục tiêu đến M6. M0 có mã framing, giao thức, đồng hồ, server và CLI cơ bản, migration và kiểm thử. M1 bổ sung `auth.c` và `auth_workers.c`; vòng lặp server điều phối phiên và kiểm tra đăng nhập. CLI hiện nằm trong `src/client/main.c`.

## 3. Vòng lặp server

### Startup

1. Đọc tham số, kiểm tra giới hạn/cổng và đường dẫn ghi được.
2. Mở log, mở SQLite, migrate và thực hiện recovery trong transaction.
3. Validate ngân hàng câu hỏi; nạp seed chỉ khi được yêu cầu, không chèn trùng mỗi lần chạy.
4. Khởi tạo hai worker auth và completion pipe nonblocking.
5. Tạo socket, `SO_REUSEADDR`, `bind`, `listen`; đặt listener và mọi socket sau `accept` sang nonblocking bằng `fcntl(F_GETFL)` rồi `F_SETFL` với `flags | O_NONBLOCK`.
6. Bắt đầu nhận kết nối sau khi toàn bộ bước khởi tạo thành công.

### Mỗi vòng lặp

1. Lấy `CLOCK_MONOTONIC`, xử lý deadline đã đến và các connection cần đóng.
2. Nếu parser còn frame hoàn chỉnh chưa dispatch do giới hạn fairness, lên lịch xử lý tiếp và dùng `poll` timeout 0; không để frame nằm chờ một lần `recv` khác.
3. Tính timeout bằng `min(thời gian đến timer gần nhất, 100 ms)`, làm tròn phù hợp; không chờ vô hạn khi có bài đang thi.
4. Đăng ký listener/completion pipe với POLLIN; client với POLLIN và chỉ thêm POLLOUT khi còn dữ liệu gửi.
5. `poll`; nếu `EINTR`, quay lại tính timer, không coi là lỗi hỏng server.
6. Đọc completion auth, accept và xử lý các client theo vòng xoay để tránh thiên vị một fd cố định.
7. Trước mỗi command hoàn chỉnh, đọc lại thời gian và chốt deadline liên quan nếu đã tới; sau đó mới kiểm tra trạng thái và thực hiện command.
8. Ghi các queue gửi có POLLOUT; giải phóng tài nguyên đã đánh dấu đóng. Tiếp tục kiểm tra timer trong các batch dài.

Giới hạn mỗi lượt cho một client: tối đa 64 KiB byte đọc/ghi và 4 command dispatch. Một frame lớn có thể được ghép qua nhiều lượt; dữ liệu đã đủ vẫn được dispatch ở lượt sau dù socket không còn POLLIN. Không dùng `sleep()` để đợi hết giờ, không gửi broadcast bằng vòng lặp chờ mỗi client gửi xong.

## 4. Bộ đệm và lỗi truyền nhận

Mỗi `connection` có `connection_id` tăng dần trong vòng đời server, fd, địa chỉ, trạng thái auth, input parser, output queue + offset, mốc hoạt động và số thứ tự event. Không dùng fd làm danh tính lâu dài vì hệ điều hành có thể tái sử dụng fd.

### Nhận

- Parser có hai pha: đọc đủ header 4 byte, rồi đọc đủ N byte JSON. N ngoài 1-262144 thì đóng kết nối; không cấp phát theo N chưa được kiểm tra.
- Input giữ tối đa một frame đang ghép cộng một read chunk 16 KiB, xử lý/tiêu thụ từng phần để không vượt giới hạn `4 + 262144 + 16384` byte.
- Nếu read chunk chứa nhiều frame, giữ phần dư và lần lượt dispatch theo budget; dừng đọc khi input không còn chỗ.
- `recv > 0`: thêm đúng số byte thực nhận, không dùng `strlen()` trên dữ liệu socket. `recv == 0`: phía kia đã đóng, không thực thi frame dở.
- `EINTR`: thử lại trong budget. `EAGAIN/EWOULDBLOCK`: đợi lượt POLLIN tiếp theo. Lỗi khác: ghi log và đóng đúng connection.
- Timeout frame dở: 10 giây từ khi nhận byte đầu của frame, không gia hạn bằng việc gửi từng byte rất chậm.

### Gửi

- Encode frame rồi thêm vào queue; trạng thái nghiệp vụ không phụ thuộc vào việc socket đã gửi hết hay chưa.
- `send > 0`: tăng offset đúng số byte. Giữ phần chưa gửi qua các vòng `poll`.
- `EAGAIN/EWOULDBLOCK`: giữ queue, chờ POLLOUT. `EINTR`: thử lại trong budget. Lỗi khác/không tiến triển: đóng connection; dùng `MSG_NOSIGNAL` trên Linux để tránh SIGPIPE làm chết server.
- Output queue tối đa 1 MiB/client. Vượt giới hạn thì ghi `SLOW_CONSUMER`, đóng client đó; bài và kết quả vẫn giữ trên server.
- Broadcast: tạo thông điệp từng người theo quyền, chỉ enqueue. Không đẩy đáp án đúng hoặc điểm chưa được công bố vào payload chung.
- POLLERR/POLLNVAL: đóng an toàn; với POLLHUP có dữ liệu đọc còn lại, xử lý các frame hoàn chỉnh trong budget rồi đóng, không chờ gửi vô hạn. Client phải dựa vào trạng thái server sau reconnect nếu không nhận được ACK.

## 5. Timer và tính nhất quán

- Khi bắt đầu, giữ `started_mono_ms`, `deadline_mono_ms = started_mono_ms + duration_ms` trong RAM; `started_at_ms`, `ends_at_ms` UTC trong DB để hiển thị/lịch sử.
- Chốt mốc bắt đầu ở cuối transaction start, ngay trước commit; nếu commit thất bại thì rollback và không mở bài. Sau commit, mốc monotonic đã chốt là căn cứ runtime; độ trễ gửi event không đổi deadline.
- `remaining_ms` luôn tính từ monotonic. Client hiển thị countdown từ `remaining_ms` tại lúc nhận; có thể đồng bộ lại bằng ATTEMPT_GET/PING, không quyết định quyền nộp dựa vào đồng hồ client.
- Với phòng, timer hết giờ finalize tất cả bài còn ACTIVE và đặt phòng FINISHED trong một transaction. Bài đã SUBMITTED giữ nguyên; công bố mọi kết quả sau commit.
- Command xử lý nối tiếp trên một luồng và transaction, do đó JOIN/START hay SUBMIT/deadline có thứ tự rõ ràng. Kiểm tra deadline tại handler vẫn bắt buộc, không chỉ dựa vào timer tick.
- Lấy thời gian qua interface có thể inject fake clock để test biên deadline chính xác.

## 6. Auth worker và các tác vụ có thể chặn

- Hai worker, hàng đợi tối đa 32 job; đầy trả `SERVER_BUSY`. Mỗi connection tối đa một job auth đang chạy; command khác ngoài PING/QUIT trong AUTH_PENDING trả `AUTH_PENDING`.
- Main thread đọc record cần verify, worker tính hash và trả kết quả kèm `connection_id` và `request_id` của job. Pipe đánh thức main; completion queue có khóa chứa dữ liệu. Tổng số job đang chờ, đang tính và chờ nhận kết quả tối đa 34.
- Main kiểm tra connection còn tồn tại và đúng thế hệ, username còn hợp lệ/không bị chiếm phiên trước khi commit. Hai đăng ký đồng thời cùng username: UNIQUE của DB quyết định, một bên nhận `USERNAME_TAKEN`.
- Không gọi mạng, SQLite hoặc phát event từ worker. Xóa buffer mật khẩu sau khi dùng; không log job payload.
- SQLite transaction nhỏ, prepared statement; đặt busy timeout tối đa 20 ms và trả `STORAGE_BUSY`, không retry vô hạn trong event loop. DB hỏng/đĩa đầy trả `STORAGE_ERROR`, không ACK thành công.
- `fsync`, commit SQLite và ghi log vào đĩa vẫn có thể gây trễ. M6 phải đo độ trễ khi chấm cả phòng; nếu vượt mục tiêu, tối ưu transaction hoặc bổ sung storage worker có thiết kế ordering rõ ràng trước nghiệm thu.

## 7. Client CLI

Giao diện dự kiến:

```text
quiz_client <host> <port>
register <username>           # hỏi mật khẩu, không echo trên TTY
login <username>              # hỏi mật khẩu
logout
rooms [offset]
room-create <count> <seconds>
room-join <room_id>
room-info <room_id>
room-leave <room_id>
room-start <room_id>
practice
attempts [offset]
attempt <attempt_id>
answer <question_id> <A|B|C|D|->
submit                       # xác nhận bằng giao diện CLI trước khi gửi bản cuối
result <attempt_id>
room-results <room_id> [offset]
help
quit
```

- `poll()` theo dõi socket và stdin; đọc input theo dòng bằng buffer, không giữ vòng lặp trong `scanf()` hoặc menu chờ câu trả lời.
- Chỉ một request đang chờ response tại một thời điểm; event vẫn được xử lý trong lúc chờ. Sau login, hiển thị hoạt động đang có và cho phép lấy lại bài bằng ATTEMPT_GET.
- Event đề thi/kết quả phải hiển thị ngay và vẽ lại prompt; event luôn chứa ID tài nguyên để không nhầm bài khi hiển thị.
- Client giữ đáp án nháp và trạng thái đã ACK. Khi submit, gửi toàn bộ bản cuối; không tự xóa bài khi timeout request vì server có thể đã commit.
- Mất kết nối: hiển thị rõ, giữ nháp trong RAM, cho reconnect/login; đồng bộ đáp án server trước khi người dùng quyết định gửi lại phần còn thiếu. Không tự nộp dựa vào countdown cục bộ.
- PING định kỳ 30 giây nếu không có request khác. Server đóng khách không hoạt động 60 giây, phiên đã login không hoạt động 120 giây; mọi frame hợp lệ làm mới mốc hoạt động, frame dở không làm mới.
- Khi stdout/stdin không phải TTY, hỗ trợ chế độ dòng đơn giản cho demo tự động; không bắt buộc dùng ncurses/readline.

## 8. Shutdown

SIGINT/SIGTERM chỉ đặt cờ yêu cầu dừng. Main ngừng accept, đóng session, giải phóng queue/worker/SQLite/log. Bài đang chạy được recovery ABORTED ở lần startup sau theo [spec dữ liệu](04-DU_LIEU.md); chưa hứa hẹn tiếp tục kỳ thi sau khi tiến trình dừng. Kết quả đã hoàn tất phải được commit trước khi báo thành công.
