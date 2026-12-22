# Quiz Online - Dự án IT4062

Ứng dụng thi trắc nghiệm theo mô hình client-server, viết bằng C11 trên Linux, sử dụng TCP Socket API và giao thức ứng dụng tự định nghĩa.

## Tài liệu để bắt đầu

| Tài liệu | Nội dung |
| --- | --- |
| [Đề bài gốc](DE_BAI.md) | Chức năng và thang điểm được chép từ ảnh |
| [Cơ sở và quyết định thiết kế](docs/00-CO_SO_VA_QUYET_DINH.md) | Đối chiếu lecture notes, công nghệ, giả định và phạm vi |
| [Đặc tả yêu cầu](docs/01-YEU_CAU.md) | Chức năng, phân quyền, trạng thái và quy tắc nghiệp vụ |
| [Đặc tả kiến trúc](docs/02-KIEN_TRUC.md) | Module, vòng lặp I/O, bộ đệm, hết giờ và client CLI |
| [Đặc tả giao thức](docs/03-GIAO_THUC.md) | Giao thức text theo dòng, response/event, lệnh, dữ liệu và lỗi |
| [Đặc tả dữ liệu](docs/04-DU_LIEU.md) | Định dạng file lưu trữ, file câu hỏi, log và khôi phục |
| [Kế hoạch thực hiện](docs/05-KE_HOACH.md) | Các mốc, công việc, phụ thuộc và điều kiện hoàn thành |
| [Kế hoạch kiểm thử và demo](docs/06-KIEM_THU_VA_DEMO.md) | Ma trận đủ 20 điểm, ca lỗi và kịch bản trình bày |

## Trạng thái hiện tại

M1 cung cấp đăng ký, đăng nhập, đăng xuất và quản lý một phiên cho mỗi tài khoản. Client và server trao đổi bằng **giao thức text theo dòng** giống bài giữa kỳ: client gửi `login alice 12345678`, server trả `200 OK LOGGED_IN 1 alice`. Server chạy một luồng duy nhất với `poll()`, giữ dữ liệu trong RAM và ghi ra file text (`users.txt`, `attempts.txt`, `rooms.txt`) sau mỗi thay đổi; mật khẩu băm PBKDF2-HMAC-SHA256 có salt. M2 có luyện tập (`PRACTICE`, `ANSWER`, `SUBMIT`, `ATTEMPT_LIST`, `ATTEMPT_GET`, `RESULT`), server tự chấm khi hết giờ. M3 hỗ trợ tạo, xem, tham gia và rời phòng chờ. M4 có thi phòng: chủ phòng bắt đầu thi, mọi thí sinh nhận cùng đề và cùng hạn giờ, điểm được công bố khi hết giờ (`ROOM_START`, `ROOM_RESULTS`).

Client chỉ chuyển tiếp: gửi nguyên văn những gì người dùng gõ và in nguyên văn những gì server trả. Mọi xử lý lệnh nằm ở server, kể cả nhận lệnh chữ thường và lệnh `help`.

Đề bài là căn cứ về phạm vi bắt buộc. Khi thay đổi một quyết định thiết kế, cập nhật đặc tả liên quan trước khi sửa mã.

## Mã nguồn

| File | Nội dung |
| --- | --- |
| `src/common/common.c` | `line_buffer` gom byte và tách dòng theo `\n`; `send_all`, `set_nonblocking`, đồng hồ |
| `src/server/main.c` | Đọc tham số, nạp file câu hỏi và dữ liệu, tạo socket lắng nghe |
| `src/server/server.c` | Vòng lặp `poll()`: accept, recv, send, đóng kết nối |
| `src/server/commands.c` | Tách lệnh và mọi hàm `handle_<lệnh>`: tài khoản, bài làm, phòng chờ, hết giờ |
| `src/server/storage.c` | Đọc/ghi `users.txt`, `attempts.txt`, `rooms.txt` |
| `src/server/auth.c` | Kiểm tra username/password, băm mật khẩu |
| `src/server/questions.c` | Đọc file câu hỏi |
| `src/server/attempts.c` | Quy tắc deadline và điểm (nhận `now`) |
| `src/server/log.c` | Ghi log mỗi sự kiện một dòng |
| `src/client/client.c` | CLI: `poll()` bàn phím và socket, chuyển tiếp byte hai chiều |

## Build và chạy

Trên Ubuntu hoặc WSL Ubuntu:

```sh
sudo apt install build-essential python3 libssl-dev
make
./bin/quiz_server --host 127.0.0.1 --port 5500
```

Trên macOS dùng OpenSSL của Homebrew (`brew install openssl`):

```sh
make CPPFLAGS=-I/opt/homebrew/opt/openssl/include LDFLAGS=-L/opt/homebrew/opt/openssl/lib
```

Mở terminal khác từ thư mục repo và chạy CLI. Dòng không có tiền tố là lệnh bạn gõ, các dòng còn lại do server trả:

```text
$ ./bin/quiz_client 127.0.0.1 5500
register student_01 matkhau123
200 OK REGISTERED 1
login student_01 matkhau123
200 OK LOGGED_IN 1 student_01
practice
200 OK ATTEMPT 1 ACTIVE 300 10
Q 32 - Cổng mặc định của HTTP là bao nhiêu?|21|25|80|443
... (9 dòng Q nữa)
answer 1 32 C
200 OK SAVED 1 32 C
submit 1
200 OK FINAL 1 SUBMITTED 1/10
attempt_list
200 OK ATTEMPTS 1
ATTEMPT 1 PRACTICE - SUBMITTED 1/10
quit
200 OK BYE
```

Dòng `Q <mã câu> <đã chọn> <nội dung>|A|B|C|D` là một câu hỏi; dùng mã câu khi trả lời. `answer 1 32 -` bỏ lựa chọn ở câu 32 của bài 1. `attempt_get 1` xem lại lựa chọn đã lưu và số giây còn lại.

Mỗi bài có 10 câu trong 300 giây. Nếu chưa nộp khi hết giờ, server chấm các đáp án đã lưu và tự gửi `EVENT RESULT 1 EXPIRED 2/10`. Nếu đã ngắt kết nối, đăng nhập lại rồi dùng `attempt_list` và `result 1`.

Gõ `help` để xem danh sách lệnh. Vì giao thức là văn bản, có thể thử trực tiếp bằng `nc 127.0.0.1 5500`.

Tham số của server:

| Tham số | Mặc định | Ý nghĩa |
| --- | --- | --- |
| `--data DIR` | `runtime` | Thư mục chứa `users.txt`, `attempts.txt`, `rooms.txt` (tự tạo) |
| `--questions FILE` | `data/questions.sample.txt` | File câu hỏi, đọc lúc khởi động |
| `--log FILE` | `<data>/server.log` | File log |

Dữ liệu được giữ qua các lần chạy. Xóa thư mục `runtime/` để bắt đầu lại từ đầu. Muốn đổi câu hỏi thì sửa file câu hỏi rồi khởi động lại server; file sai định dạng thì server báo `line <n>: <lý do>` và không chạy. Định dạng các file xem [đặc tả dữ liệu](docs/04-DU_LIEU.md).

## Thử phòng thi với hai client

Mở hai client và đăng nhập bằng hai tài khoản khác nhau đang rảnh, ví dụ chủ phòng `teacher`.

Trên client chủ phòng, tạo đề 10 câu với thời gian thi 300 giây:

```text
room_create 10 300
200 OK ROOM 1
```

Trên client thí sinh:

```text
room_list
200 OK ROOMS 1
ROOM 1 teacher WAITING 10 300 0
room_join 1
200 OK JOINED 1 1
EVENT ROOM_UPDATED 1 WAITING 1
```

Chủ phòng tự nhận `EVENT ROOM_UPDATED` khi thí sinh vào hoặc rời phòng (`room_leave 1` để rời khi phòng còn chờ). Gõ lại `room_join 1` khi đã ở trong phòng chỉ trả sĩ số hiện tại. Đóng kết nối vẫn giữ chỗ.

Chủ phòng bắt đầu thi; thí sinh nhận đề ngay cả khi đang chờ gõ lệnh:

```text
room_start 1                                   (chủ phòng)
200 OK STARTED 1 300
EVENT EXAM_STARTED 1 1 ACTIVE 300 10           (thí sinh, kèm 10 dòng Q)
answer 1 7 A
200 OK SAVED 1 7 A
submit 1
200 OK FINAL 1 SUBMITTED PENDING
```

Nộp sớm chỉ nhận `PENDING`. Hết 300 giây, server chấm bài chưa nộp, rồi gửi `EVENT RESULT 1 SUBMITTED 7/10` và `EVENT ROOM_FINISHED 1`. Sau đó thí sinh xem lại bằng `result 1`, chủ phòng xem bảng điểm bằng `room_results 1`:

```text
room_results 1
200 OK RESULTS 1 1
R student SUBMITTED 7/10
```

Mỗi phòng có 1–50 câu, 30–7200 giây và tối đa 32 thí sinh. Mỗi tài khoản chỉ có một hoạt động đang diễn ra. Thí sinh offline lúc bắt đầu vẫn có bài; đăng nhập lại rồi dùng `attempt_list` và `attempt_get <id>` để làm tiếp. Nếu server khởi động lại khi phòng đang thi, phòng chuyển FINISHED và mọi bài của phòng thành ABORTED.

## Kiểm thử

```sh
make test
make test-integration
make test-sanitize
```

`make test` chạy unit test C cho tách dòng, mật khẩu, lưu/đọc file dữ liệu, file câu hỏi và quy tắc deadline/điểm. `make test-integration` chạy server và CLI qua TCP localhost với thư mục dữ liệu và log tạm. `make test-sanitize` chạy cả hai nhóm với AddressSanitizer và UndefinedBehaviorSanitizer.
