# Quiz Online - Dự án IT4062

Ứng dụng thi trắc nghiệm theo mô hình client-server, dự kiến triển khai bằng C trên Linux, sử dụng TCP Socket API và giao thức ứng dụng tự định nghĩa.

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

Đã chuẩn bị đề bài, kế hoạch và bộ đặc tả v1; chưa có mã nguồn hay chương trình để chạy. Các lệnh build/run trong tài liệu là giao diện dự kiến, sẽ được thực hiện từ mốc M0.

Đề bài là căn cứ về phạm vi bắt buộc. Những lựa chọn như C11, `poll()`, CLI, JSON, SQLite và cách xử lý mất kết nối là quyết định thiết kế của dự án, được ghi rõ trong bộ tài liệu; không phải yêu cầu bổ sung từ giảng viên. Khi thay đổi một quyết định, cập nhật các spec liên quan trước khi sửa mã.
