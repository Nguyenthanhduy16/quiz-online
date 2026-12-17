# Quiz Online - Dự án IT4062

Ứng dụng thi trắc nghiệm theo mô hình client-server, viết bằng C11 trên Linux, sử dụng TCP Socket API và giao thức ứng dụng tự định nghĩa.

## Tài liệu để bắt đầu

| Tài liệu | Nội dung |
| --- | --- |
| [Đề bài gốc](DE_BAI.md) | Chức năng và thang điểm được chép từ ảnh |
| [Cơ sở và quyết định thiết kế](docs/00-CO_SO_VA_QUYET_DINH.md) | Đối chiếu lecture notes, công nghệ, giả định và phạm vi |
| [Đặc tả yêu cầu](docs/01-YEU_CAU.md) | Chức năng, phân quyền, trạng thái và quy tắc nghiệp vụ |
| [Đặc tả kiến trúc](docs/02-KIEN_TRUC.md) | Module, vòng lặp I/O, bộ đệm, timer và client CLI |
| [Đặc tả giao thức](docs/03-GIAO_THUC.md) | Giao thức text theo dòng, response/event, lệnh, dữ liệu và lỗi |
| [Đặc tả dữ liệu](docs/04-DU_LIEU.md) | Lược đồ lưu trữ, transaction, chấm điểm, log và khôi phục |
| [Kế hoạch thực hiện](docs/05-KE_HOACH.md) | Các mốc, công việc, phụ thuộc và điều kiện hoàn thành |
| [Kế hoạch kiểm thử và demo](docs/06-KIEM_THU_VA_DEMO.md) | Ma trận đủ 20 điểm, ca lỗi và kịch bản trình bày |

## Trạng thái hiện tại

M1 cung cấp đăng ký, đăng nhập, đăng xuất và quản lý một phiên cho mỗi tài khoản. Client và server trao đổi bằng **giao thức text theo dòng** giống bài giữa kỳ: client gửi `LOGIN alice 12345678`, server trả `200 OK LOGGED_IN 1 alice`. Server chạy một luồng duy nhất với `poll()`, lưu tài khoản trên SQLite với mật khẩu băm PBKDF2-HMAC-SHA256 có salt và ghi log dạng văn bản. M2 đã có ngân hàng câu hỏi và luyện tập (`PRACTICE`, `ANSWER`, `SUBMIT`, `ATTEMPT_LIST`, `ATTEMPT_GET`, `RESULT`). Server tự chấm khi hết giờ. CLI hiển thị đề, lựa chọn đã lưu và điểm bằng tiếng Việt trên terminal. Khi chạy qua pipe, client in nguyên dòng giao thức. Thi theo phòng bắt đầu ở M3.

Đề bài là căn cứ về phạm vi bắt buộc. Khi thay đổi một quyết định thiết kế, cập nhật đặc tả liên quan trước khi sửa mã.

## Mã nguồn

| File | Nội dung |
| --- | --- |
| `src/common/common.c` | `line_buffer` gom byte và tách dòng theo `\n`; `send_all`, `set_nonblocking`, đồng hồ |
| `src/server/main.c` | Đọc tham số, mở log và DB, tạo socket lắng nghe |
| `src/server/server.c` | Vòng lặp `poll()`: accept, recv, send, đóng kết nối |
| `src/server/commands.c` | Tách lệnh và các hàm `handle_<lệnh>` |
| `src/server/auth.c` | Kiểm tra username/password, băm mật khẩu |
| `src/server/db.c` | Lược đồ SQLite, chọn câu hỏi không lặp, transaction và câu truy vấn |
| `src/server/questions.c` | Đọc/kiểm tra file câu hỏi |
| `src/server/attempts.c` | Quy tắc deadline và điểm (nhận `now`), bảng deadline của bài đang làm |
| `src/server/log.c` | Ghi log mỗi sự kiện một dòng |
| `src/client/client.c` | CLI: `poll()` bàn phím và socket, gửi lệnh, in response/event |

## Build và chạy

Trên Ubuntu hoặc WSL Ubuntu:

```sh
sudo apt install build-essential python3 libsqlite3-dev libssl-dev
make
./bin/quiz_server --host 127.0.0.1 --port 5500
```

Trên macOS dùng OpenSSL của Homebrew (`brew install openssl`):

```sh
make CPPFLAGS=-I/opt/homebrew/opt/openssl/include LDFLAGS=-L/opt/homebrew/opt/openssl/lib
```

Mở terminal khác từ thư mục repo và chạy CLI:

```sh
./bin/quiz_client 127.0.0.1 5500
> register student_01 matkhau123
200 OK REGISTERED 1
> login student_01 matkhau123
200 OK LOGGED_IN 1 student_01
> practice
Bài 1 · Đang làm · 10 câu · Còn 05:00
Trả lời bằng answer 1 <mã câu> <A|B|C|D|-> · Nộp bằng submit 1

Câu 32  Cổng mặc định của HTTP là bao nhiêu?
  A. 21
  B. 25
  C. 80
  D. 443
... (9 câu nữa)
> answer 1 32 C
Bài 1 · Câu 32 · Đã lưu C
> submit 1
Bài 1 · Đã nộp · Đúng 1/10 câu
> attempt_list
Số bài đã tìm thấy: 1
Bài 1 · Đã nộp · Đúng 1/10 câu
> logout
200 OK LOGGED_OUT
> quit
200 OK BYE
```

Cần nạp ngân hàng câu hỏi (mục dưới) trước khi `practice`. Đề được chọn ngẫu nhiên. Dùng mã câu hiển thị khi trả lời. Ví dụ `answer 1 32 -` bỏ lựa chọn ở câu 32 của bài 1. Gõ `attempt_get 1` để xem lại lựa chọn đã lưu và thời gian còn lại lúc lấy đề.

Mỗi bài có 10 câu trong 300 giây. Nếu bạn chưa nộp khi hết giờ, server chấm các đáp án đã lưu và tự gửi kết quả, ví dụ `Bài 1 · Hết giờ · Đúng 2/10 câu`. Nếu đã ngắt kết nối, đăng nhập lại rồi dùng `attempt_list` và `result 1` với mã bài tương ứng.

Gõ `help` để xem danh sách lệnh. Vì giao thức là văn bản, có thể thử trực tiếp bằng `nc 127.0.0.1 5500`.

Server tạo `runtime/quiz.db` và `runtime/server.log` theo mặc định. Dùng `--db` và `--log` để chọn đường dẫn khác. Dữ liệu được giữ qua các lần chạy.

Nạp ngân hàng câu hỏi một lần trước khi chạy server (chế độ offline: kiểm tra cả file, ghi một transaction rồi thoát; không chạy lúc server đang dùng cùng DB):

```sh
./bin/quiz_server --db ./runtime/quiz.db --import-questions ./data/questions.sample.txt
Imported 60 questions from ./data/questions.sample.txt
```

File lỗi hoặc có ID đã nằm trong DB thì không câu nào được ghi; lỗi báo dạng `line <n>: <lý do>`. Định dạng file xem [đặc tả dữ liệu](docs/04-DU_LIEU.md#6-ngân-hàng-câu-hỏi).

## Kiểm thử

```sh
make test
make test-integration
make test-sanitize
```

`make test` chạy unit test C cho tách dòng, mật khẩu, SQLite, ngân hàng câu hỏi và quy tắc deadline/điểm. `make test-integration` chạy server và CLI qua TCP localhost với DB và log tạm. `make test-sanitize` chạy cả hai nhóm với AddressSanitizer và UndefinedBehaviorSanitizer.
