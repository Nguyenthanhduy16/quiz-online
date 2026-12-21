# Cơ sở và quyết định thiết kế v2

## 1. Nguồn đã đọc

- [Đề bài dự án](../DE_BAI.md): yêu cầu bắt buộc và 13 tiêu chí, tổng 20 điểm.
- Lecture notes thực tế: `/home/duy/2026.1/IT4062/1-Docs/IT4062_ThuchanhLapTrinhMang_LectureNotes_1.pdf`, bài giảng IT4062, nhóm tác giả Lã Thế Vinh, Trương Diệu Linh, Lê Bá Vui, Bùi Trọng Tùng; lời nói đầu ghi ngày 15/09/2025.
- README và ví dụ socket trong repo `/home/duy/2026.1/IT4062`, đặc biệt `4-Chap4/L5-IOMultiPlexing/select_server.c`, dùng để đối chiếu môi trường và cách tổ chức bộ đệm; không coi các ví dụ này là yêu cầu của đề bài.
- Bài giữa kỳ `IT4062/GK` (server/client quản lý bãi đỗ xe): giao thức text `COMMAND [PARAM...]` → `<CODE> <STATUS> [PAYLOAD]`. Từ v2, dự án dùng cùng phong cách giao thức và cách viết handler để mã dễ đọc và dễ trình bày.

Đường dẫn người dùng mô tả `1-Docs IT4062_ThuchanhLapTrinhMang` không phải một thư mục tồn tại; file PDF trên là tài liệu khớp tên trong thư mục `1-Docs`.

Số trang dưới đây là **số in trên tài liệu**; từ phần nội dung, trang PDF trên trình xem thường nhỏ hơn 1. Ví dụ trang in 114 là trang PDF 113.

## 2. Đối chiếu bài giảng với dự án

| Nguồn | Nội dung sử dụng | Áp dụng vào dự án |
| --- | --- | --- |
| Chương 1, §1.1.3-1.1.4, tr. 8-9; §1.2, tr. 11-14 | C/C++, client-server, môi trường Linux | Hai chương trình C: server và client; build bằng GCC/Make trên Linux |
| Chương 2, §2.2, tr. 16-21 | Địa chỉ socket và thứ tự byte | IPv4, cổng cấu hình được |
| Chương 2, §2.3, tr. 22-40 | Vòng đời TCP; `send`, `recv`, `close` | Kết nối dài, bộ đệm riêng, xử lý gửi thiếu và đóng kết nối |
| Chương 2, §2.3, tr. 28-32; §2.5, tr. 46-47 | Số byte thực gửi/nhận; thử nghiệm TCP hướng dòng | Không giả định một `recv()` tương ứng một request; gom byte và tách theo `\n`; kiểm thử chia/gộp dòng |
| Chương 3, §3.1, tr. 48-52 | Blocking, nonblocking, `EAGAIN`/`EWOULDBLOCK` | Listener và socket client nonblocking, không chờ một client trong vòng lặp mạng |
| Chương 3, §3.4, tr. 71-83 | Luồng và phối hợp công việc | Đã cân nhắc mô hình mỗi client một luồng; v2 chọn một luồng `poll` để không cần khóa trạng thái phòng/bài |
| Chương 3, §3.5, tr. 84-101; Hình 3.6, tr. 89 | Multiplexing, `select`, `poll` | Dùng `poll()` theo dõi listener và các client; timeout của `poll` dùng để kiểm tra hết giờ |
| Chương 4, §4.3, tr. 113-116 | Text/binary, server chủ động, phiên, xác thực, quyền | Giao thức text theo dòng; response có mã số và event `EVENT ...`; phiên gắn kết nối; quyền chủ phòng |
| Chương 5, §5.1, tr. 118-122 | OpenSSL và khả năng bảo mật kết nối | Dùng thư viện crypto cho hash mật khẩu; TLS là phần mở rộng sau bản đủ điểm |

Các thông số, command, schema và quy tắc thi trong các spec là thiết kế mới của dự án, không được trình bày như trích nguyên văn lecture notes. Các đoạn code minh họa trong bài giảng cần được hoàn thiện xử lý lỗi khi đưa vào dự án. Đặc biệt, TCP có thể trả về một phần thông điệp ngay cả khi thông điệp nhỏ hơn buffer; phải dựa vào ký tự `\n` để biết đã nhận đủ một dòng.

## 3. Quyết định công nghệ

| ID | Quyết định v1 | Lý do và giới hạn |
| --- | --- | --- |
| ADR-01 | C11, POSIX Socket API, Linux/Ubuntu hoặc WSL | Bám nội dung thực hành; compiler flags dự kiến `-std=c11 -Wall -Wextra -Wpedantic` |
| ADR-02 | TCP/IPv4, một kết nối dài cho mỗi client | Lệnh, bài thi và event cần đúng thứ tự; thể hiện rõ xử lý truyền dòng |
| ADR-03 | Một luồng duy nhất dùng `poll()` + socket nonblocking | Quản lý phòng/timer tập trung, không cần mutex; `poll()` có trong notes và không có giới hạn `FD_SETSIZE` của `select()` |
| ADR-04 | Giao thức text theo dòng UTF-8, kết thúc `\n`, response `<CODE> <STATUS> [...]` như bài GK | Dễ đọc, test được bằng `nc`, không cần thư viện JSON. Đổi lại nội dung câu hỏi không được chứa `\|` hoặc xuống dòng. Thay cho định dạng 4 byte độ dài + JSON của v1 |
| ADR-05 | Client CLI dùng `poll()` cho socket và stdin, chỉ chuyển tiếp byte hai chiều | Có thể nhận đề/kết quả khi người dùng chưa gõ gì. Mọi xử lý lệnh (kể cả chữ thường, HELP) nằm ở server, client không cần biết giao thức |
| ADR-06 | Dữ liệu trong mảng RAM của server, lưu ra file text (`users.txt`, `attempts.txt`, `rooms.txt`) sau mỗi thay đổi | Không cần thư viện DB; một luồng nên không cần transaction. Ghi `.tmp` rồi `rename` để không để lại file ghi dở. Đổi lại giới hạn số bản ghi cố định và mỗi lần lưu ghi lại cả file. Thay cho SQLite của v2 |
| ADR-07 | OpenSSL libcrypto, PBKDF2-HMAC-SHA256 10000 vòng, chạy trong luồng chính | Không lưu mật khẩu rõ. Mỗi lần băm vài mili giây nên không cần thread riêng. Thay cho thiết kế 600000 vòng + worker của v1 |
| ADR-08 | Không dùng framework web làm đường truyền chính | Bản đầu có client/server trực tiếp bằng socket để trình bày rõ các kỹ thuật của môn học |

Dependency: GCC, Make và OpenSSL development library (libcrypto). Python 3 chỉ dùng cho integration test.

TLS chưa nằm trong bản v1. TCP thuần chỉ dùng cho môi trường lab với tài khoản thử nghiệm; việc hash mật khẩu trong file dữ liệu không mã hóa lưu lượng đăng nhập. Nếu triển khai qua mạng không tin cậy, cần bổ sung TLS và kiểm thử trước khi sử dụng tài khoản thật.

## 4. Các giả định nghiệp vụ để có thể triển khai

| ID | Điểm chưa được đề bài quy định | Quyết định v1 |
| --- | --- | --- |
| A-01 | Ai được bắt đầu thi? | Chỉ chủ phòng |
| A-02 | Chủ phòng có làm bài không? | Chủ phòng chỉ tổ chức; không là thí sinh trong phòng mình tạo |
| A-03 | Số phòng/bài đang tham gia | Mỗi tài khoản tối đa một hoạt động chưa kết thúc: sở hữu phòng, tham gia phòng hoặc luyện tập |
| A-04 | Câu hỏi và đáp án | Mỗi câu có bốn lựa chọn A-D, đúng một lựa chọn; số câu đúng là điểm chính |
| A-05 | Cấu hình luyện tập | Preset cố định 10 câu/300 giây; có thể cấu hình lại trên server trước khi chạy |
| A-06 | Nộp sớm và công bố điểm | Luyện tập công bố ngay; thi phòng chỉ công bố khi hết giờ, kể cả mọi người đã nộp sớm |
| A-07 | Hết giờ nhưng chưa nộp | Server tự chấm các đáp án đã lưu; câu chưa chọn tính sai |
| A-08 | Mất kết nối | Không dừng đồng hồ. Đăng nhập lại và lấy trạng thái hiện có; không tham gia mới vào phòng đang thi |
| A-09 | Thí sinh offline lúc bắt đầu | Vẫn thuộc danh sách đã chốt, vẫn có bài và deadline như mọi người; có thể kết nối lại |
| A-10 | Xem kết quả | Thành viên xem điểm của mình; chủ phòng xem bảng điểm của phòng; người ngoài không xem được |
| A-11 | Server khởi động lại | Giữ tài khoản/lịch sử/phòng chờ; hủy hiệu lực bài đang thi bằng trạng thái ABORTED, không chấm thành điểm thi hợp lệ |
| A-12 | Ngân hàng câu hỏi | Nạp từ file seed ở server; chưa có giao diện CRUD câu hỏi |

Các giả định này là baseline của spec v1, có thể sửa khi người dùng/giảng viên có yêu cầu khác; không cần giải quyết chúng bằng cách tự bổ sung chức năng lớn.

## 5. Phạm vi

Bản đủ đề bao gồm đầy đủ chức năng và tiêu chí 20 điểm, cộng các phần cần để chúng hoạt động nhất quán: rời phòng chờ, lưu đáp án, đăng nhập lại để lấy bài, lưu lịch sử, giới hạn tài nguyên và kiểm tra lỗi.

v2 chủ động bỏ các cơ chế của v1 không nằm trong đề: kiểm tra JSON chặt, request ID, heartbeat và timeout idle, timeout dòng gửi dở, giới hạn fairness mỗi lượt, worker băm mật khẩu, ẩn mật khẩu trên terminal, phân trang. Nếu cần lại, cập nhật spec trước khi thêm.

Để sau bản đủ đề: GUI/web gateway, TLS, quản trị câu hỏi, đổi/khôi phục mật khẩu, nhiều đáp án đúng, xếp hạng toàn hệ thống, chống gian lận, triển khai Internet, nhiều server và phục hồi tiếp tục bài đang thi sau crash. Không lập lịch các phần này trước khi M6 đạt nghiệm thu.
