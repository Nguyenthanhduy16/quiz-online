# Quiz Online - Dự án IT4062

Ứng dụng thi trắc nghiệm theo mô hình client-server, viết bằng C11 trên Linux, sử dụng TCP Socket API và giao thức ứng dụng tự định nghĩa.

## Tài liệu để bắt đầu

| Tài liệu | Nội dung |
| --- | --- |
| [Đề bài gốc](DE_BAI.md) | Chức năng và thang điểm được chép từ ảnh |
| [Cơ sở và quyết định thiết kế](docs/00-CO_SO_VA_QUYET_DINH.md) | Đối chiếu lecture notes, công nghệ, giả định và phạm vi |
| [Đặc tả yêu cầu](docs/01-YEU_CAU.md) | Chức năng, phân quyền, trạng thái và quy tắc nghiệp vụ |
| [Đặc tả kiến trúc](docs/02-KIEN_TRUC.md) | Module, vòng lặp I/O, bộ đệm, timer và client CLI |
| [Đặc tả giao thức](docs/03-GIAO_THUC.md) | Framing TCP, request/response/event, lệnh, dữ liệu và lỗi |
| [Đặc tả dữ liệu](docs/04-DU_LIEU.md) | Lược đồ lưu trữ, transaction, chấm điểm, log và khôi phục |
| [Kế hoạch thực hiện](docs/05-KE_HOACH.md) | Các mốc, công việc, phụ thuộc và điều kiện hoàn thành |
| [Kế hoạch kiểm thử và demo](docs/06-KIEM_THU_VA_DEMO.md) | Ma trận đủ 20 điểm, ca lỗi và kịch bản trình bày |

## Trạng thái hiện tại

M0 cung cấp server TCP dùng `poll()`, CLI với các lệnh `ping`, `help` và `quit`, cùng migration SQLite và log kết nối JSON Lines. Tài khoản, luyện tập và thi theo phòng nằm trong các mốc M1–M5.

Đề bài là căn cứ về phạm vi bắt buộc. Các lựa chọn về C11, `poll()`, CLI, JSON, SQLite và khôi phục kết nối được ghi trong đặc tả. Khi thay đổi một quyết định, cập nhật đặc tả liên quan trước khi sửa mã.

## Build và chạy M0

Trên Ubuntu hoặc WSL Ubuntu, cài GCC, Make, Python 3, pkg-config, cJSON và SQLite 3.37 trở lên.

```sh
sudo apt install build-essential pkg-config python3 libcjson-dev libsqlite3-dev
make
./bin/quiz_server --host 127.0.0.1 --port 5500
```

Mở terminal khác từ thư mục repo và chạy CLI. Gõ `ping` để kiểm tra phản hồi rồi gõ `quit` để đóng kết nối.

```sh
./bin/quiz_client 127.0.0.1 5500
```

Server tạo `runtime/quiz.db` và `runtime/server.jsonl` theo mặc định. Dùng `--db` và `--log` để chọn đường dẫn khác. Server áp dụng migration khi khởi động và giữ dữ liệu qua các lần chạy.

## Kiểm thử M0

```sh
make test
make test-integration
make test-sanitize
```

`make test` kiểm tra framing, giao thức và transaction SQLite. `make test-integration` chạy server và CLI qua TCP localhost, dùng DB và log tạm. `make test-sanitize` chạy cả hai bộ với AddressSanitizer và UndefinedBehaviorSanitizer.
