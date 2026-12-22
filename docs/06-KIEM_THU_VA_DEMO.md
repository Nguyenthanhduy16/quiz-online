# Kế hoạch kiểm thử và demo

## 1. Trạng thái và môi trường

Ma trận bên dưới mô tả kiểm thử cho M0–M6. Kết quả chạy được ghi theo từng mốc.

- Unit test C cho `line_buffer`, kiểm tra tài khoản, đọc/ghi file dữ liệu, file câu hỏi, chấm điểm và deadline (truyền `now` giả vào hàm nghiệp vụ).
- Integration test Python stdlib làm client TCP theo đúng spec; tự build/chạy server, chọn port trống và tạo thư mục dữ liệu, file câu hỏi và log tạm.
- Smoke test bằng client CLI thật để kiểm tra giao diện nhận event; không chỉ chứng minh server qua client Python.
- Test concurrency đồng bộ bằng barrier/event hoặc polling có timeout, tránh phụ thuộc `sleep` ngẫu nhiên. Deadline biên kiểm tra bằng thời gian giả trong unit test; integration dùng thời lượng hợp lệ ngắn nhất 30 giây.
- Mọi trường hợp phải xác nhận response, dữ liệu trong file phù hợp và không ảnh hưởng session/client khác khi có lỗi.

### Kết quả tối giản (bỏ SQLite)

Bản này thay SQLite bằng mảng RAM + file text và chuyển mọi xử lý lệnh về server. Các mục kết quả M0–M3 bên dưới là lịch sử của bản dùng SQLite; các file `test_db.c` và `test_question_import.py` nhắc tới ở đó đã bị xóa.

- Môi trường: macOS 27.2 (Apple Silicon), Apple clang qua lệnh `gcc`, OpenSSL 3 của Homebrew. Build sạch với `-std=c11 -Wall -Wextra -Wpedantic`, không còn link `-lsqlite3`.
- `make test` đạt 5 bộ C. Bộ mới [lưu trữ](../tests/unit/test_storage.c) ghi rồi đọc lại users/attempts/rooms, kiểm tra bài ACTIVE thành ABORTED sau restart (DATA-02), thư mục rỗng ở lần chạy đầu và từ chối file sai ID hoặc sai số đáp án. [Bộ câu hỏi](../tests/unit/test_questions.c) bỏ các ca UTF-8/ký tự điều khiển vì parser không còn kiểm tra chúng.
- `make test-integration` đạt 40 ca, chạy lặp 4 lần đều đạt. Thay đổi chính: lệnh chữ thường được chấp nhận (NET-03), CLI chuyển tiếp nguyên byte (`test_cli_forwards_bytes_unchanged`), `HELP` do server trả, DATA-04 mô phỏng lỗi ghi bằng cách bỏ quyền ghi thư mục dữ liệu, phòng RUNNING/FINISHED dựng bằng cách sửa `rooms.txt` khi server dừng.
- Cả hai nhóm đạt với UBSan riêng. `make test-sanitize` (ASan) vẫn dừng ở bước khởi tạo với lỗi `asan_init_is_running` trên máy này, **chưa xác nhận**; cần chạy lại trên Ubuntu.

### Kết quả M0 và M1 (v2)

Bản v2 viết lại M0/M1 theo giao thức text theo dòng. Kết quả của bản v1 (JSON + worker) vẫn còn trong lịch sử git nhưng không còn áp dụng.

- Môi trường đã chạy: macOS 27.2 (Apple Silicon), Apple clang qua lệnh `gcc`, SQLite của macOS SDK, OpenSSL 3 của Homebrew. Build sạch với `-std=c11 -Wall -Wextra -Wpedantic`, không có cảnh báo.
- `make test` đạt 3 bộ C: [tách dòng](../tests/unit/test_line_buffer.c) (NET-01..03), [mật khẩu](../tests/unit/test_auth.c) (AUTH-01/02), [SQLite](../tests/unit/test_db.c) (AUTH-01/03).
- `make test-integration` đạt 20 ca. [Bộ truyền dòng](../tests/integration/test_transport.py) gồm hai client độc lập, dòng gửi từng byte, gộp dòng, dòng lỗi/quá dài, gửi thiếu, dòng dở không chặn client khác, client chậm bị đóng, ngắt giữa dòng, giới hạn 128 kết nối và CLI nhận event khi đang chờ bàn phím. [Bộ tài khoản](../tests/integration/test_auth.py) gồm AUTH-01..07, ACL-01, ACL-04, LOG-01/02 và CLI chạy bằng pipe.
- Chạy cả hai nhóm với UndefinedBehaviorSanitizer: đạt. AddressSanitizer của Apple clang trên máy này dừng ngay khi khởi động (lỗi nội bộ `asan_init_is_running`, trước khi chạy code dự án), nên `make test-sanitize` **chưa được xác nhận**. Cần chạy lại build, `make test-integration` và `make test-sanitize` trên Ubuntu trước nghiệm thu.

### Kết quả M2/P2-01

- Cùng môi trường như M0/M1. Build sạch, không có cảnh báo.
- `make test` đạt 4 bộ C; bộ mới [ngân hàng câu hỏi](../tests/unit/test_questions.c) kiểm tra dòng hợp lệ/lỗi, biên 1024/256 byte, UTF-8 sai, file mẫu đủ 50 câu và chọn đề bằng bộ sinh số cố định (QB-01, QB-02, QB-04). [Bộ SQLite](../tests/unit/test_db.c) thêm import, ID trùng với DB, snapshot trong transaction, rollback và DATA-05.
- `make test-integration` đạt 24 ca; 4 ca mới trong [bộ import](../tests/integration/test_question_import.py) (QB-01..03).
- Cả hai nhóm đạt với UndefinedBehaviorSanitizer. AddressSanitizer vẫn chưa xác nhận được trên máy này (như M0/M1).

### Kết quả M2/P2-02

- `make test` đạt 5 bộ C. Bộ mới [quy tắc bài làm](../tests/unit/test_attempts.c) kiểm tra biên deadline−1/deadline/deadline+1 (SUB-04), giây còn lại, điểm hiển thị và bảng deadline. [Bộ SQLite](../tests/unit/test_db.c) thêm tạo bài, một practice ACTIVE mỗi user, lưu/đổi/xóa đáp án, chấm 6 đúng/2 sai/2 trống (PRA-02), chốt lần hai không chấm lại (SUB-03) và recovery (DATA-02 phần luyện tập).
- `make test-integration` đạt 31 ca; 7 ca mới trong [bộ luyện tập](../tests/integration/test_practice.py): PRA-01 (10 câu không trùng, 300 giây, dòng `Q` không có đáp án đúng), PRA-02/SUB-01/SUB-02, SUB-03 (ngắt ngay sau SUBMIT rồi gửi lại), ACL-03, restart chuyển bài đang làm sang ABORTED, ngân hàng thiếu câu.
- Cả hai nhóm đạt với UndefinedBehaviorSanitizer.

### Kết quả M2/P2-03

- Trên macOS, 5 bộ unit test và 33 ca tích hợp đạt cả khi chạy thường và khi bật riêng UBSan. AddressSanitizer dừng khi khởi tạo với lỗi `asan_init_is_running`.
- [PracticeExpiryTests](../tests/integration/test_practice.py) dùng `quiz_server_short` do `make test-integration` biên dịch với thời lượng 2 giây. PRA-01 vẫn kiểm tra thời lượng 300 giây của server chính.
- PRA-03 kiểm tra bài để im nhận EVENT RESULT, bài offline xem lại sau đăng nhập, đáp án sau chốt bị từ chối và SUBMIT lặp trả cùng điểm. DATA-04 mô phỏng lỗi cập nhật trạng thái bằng trigger SQLite trên DB tạm. Server từ chối đáp án muộn trong lúc ghi lỗi và tự chấm lại khi bỏ trigger.

### Kết quả M2/P2-04

- [PracticeCliTests](../tests/integration/test_practice.py) chạy client C trên terminal giả lập với server thật. PRA-01..03 và SUB-01 kiểm tra 10 câu, bốn lựa chọn mỗi câu, lưu và bỏ chọn, lấy lại đề, nộp bài có câu đúng/sai/trống, xem lịch sử và nhận điểm khi đang chờ gõ lệnh.
- [Kiểm thử truyền dòng](../tests/integration/test_transport.py) tách đề thành hai lần gửi. Client chờ câu cuối trước khi gửi lệnh tiếp theo và giữ nguyên dữ liệu qua pipe.
- Trên macOS, 5 bộ unit test và 36 ca tích hợp đạt khi chạy thường và với UBSan. AddressSanitizer vẫn dừng ở bước khởi tạo với lỗi `asan_init_is_running`.

### Kết quả M3

- [9 ca phòng chờ](../tests/integration/test_rooms.py) kiểm tra ROOM-01..06, ACL-02/04 và log thành viên. Có hai client tranh chỗ cuối, JOIN lặp khi đầy, khởi động lại server, lỗi SQLite lúc JOIN và kiểm tra người nhận event. Hai ca CLI dùng terminal giả lập cho chủ phòng và thí sinh.
- Các ca RUNNING và FINISHED dùng dữ liệu dựng sẵn trong SQLite tạm. M3 kiểm tra quyền START, phòng rỗng, trạng thái và số câu còn hoạt động. Việc phát đề và kiểm thử JOIN cùng lúc START thuộc M4.
- Trên macOS, 5 bộ unit test và 45 ca tích hợp đạt khi chạy thường và với UBSan. AddressSanitizer dừng khi khởi tạo với lỗi `asan_init_is_running`.

### Kết quả M4

- [4 ca thi phòng](../tests/integration/test_exam.py) chạy bằng `quiz_server_short` (phòng tối thiểu 1 giây). EXAM-02/03 và ACL-02: ba thí sinh, một người offline, cùng đề và thứ tự câu, START lặp và JOIN/LEAVE khi RUNNING bị từ chối, người offline đăng nhập lại lấy đúng bài. SUB-05/06, RES-01..03 và ACL-04: một người nộp sớm, một người chỉ lưu đáp án, một người offline; trước hạn chỉ có PENDING/RESULT_NOT_AVAILABLE/ROOM_NOT_FINISHED; đến hạn mỗi người nhận EVENT RESULT rồi ROOM_FINISHED, bảng điểm sắp theo username, thí sinh không xem được bảng điểm. DATA-02: restart khi đang thi chuyển phòng FINISHED và cả bài đã nộp thành ABORTED. Một ca CLI nhận đề khi đang chờ gõ lệnh.
- [test_storage](../tests/unit/test_storage.c) thêm ca khôi phục phòng RUNNING và từ chối file có bài trỏ tới phòng không tồn tại.
- Trên macOS, 5 bộ unit test và 44 ca tích hợp đạt khi chạy thường (3 lần liên tiếp) và với UBSan. AddressSanitizer vẫn dừng khi khởi tạo (`asan_init_is_running`), cần chạy `make test-sanitize` trên Linux.

### Kết quả M5

- [test_exam](../tests/integration/test_exam.py) thêm 2 ca. P5-01, AUTH-06, RES-03: thí sinh lưu đáp án rồi mất kết nối, đăng nhập lại thấy đáp án đã lưu và thời gian còn lại, làm tiếp, offline lúc hết giờ rồi đăng nhập xem điểm; log có hai lần DISCONNECT của người đó. DATA-01/02: restart sau khi có phòng FINISHED, bài luyện tập SUBMITTED và phòng WAITING có thành viên; tất cả còn nguyên, phải đăng nhập lại, không có ATTEMPT_ABORTED. Ca EXAM-02 kiểm tra thêm dòng log `PERMISSION_DENIED ... command=ROOM_START room=1 result=NOT_OWNER` (LOG-01).
- [test_practice](../tests/integration/test_practice.py) thêm DATA-05 (xóa một câu khỏi file câu hỏi rồi restart: bài cũ hiện `Q <id> A (deleted)|-|-|-|-`, điểm đã chấm không đổi) và LOG-02 (log ghi vào `/dev/full`: server báo stderr, vẫn chấm bài hết giờ). Ca LOG-02 chỉ chạy trên Linux, bị bỏ qua trên macOS.
- [test_storage](../tests/unit/test_storage.c) thêm DATA-03: không tạo được file tạm thì `storage_save` trả lỗi, `attempts.txt` cũ còn nguyên; lần lưu sau ghi bù.
- Lệnh phòng thất bại ghi log kèm `command=` và `room=`; lỗi 403 ghi thành `PERMISSION_DENIED` (`fail_room` trong `commands.c`).
- Trên macOS, 5 bộ unit test và 48 ca tích hợp (1 ca bỏ qua) đạt khi chạy thường (3 lần liên tiếp) và với UBSan. AddressSanitizer và ca LOG-02 cần chạy trên Linux.

## 2. Ma trận tiêu chí chấm điểm

| FR | Tiêu chí | Điểm | Test chính | Bằng chứng nghiệm thu cần có |
| --- | --- | ---: | --- | --- |
| FR-01 | Xử lý truyền dòng | 1 | NET-01..04 | Dòng chia/gộp, UTF-8 và gửi thiếu đúng |
| FR-02 | Cơ chế vào/ra socket server | 2 | IO-01..03, LOAD-01..02 | Nhiều client, client chậm, timer vẫn chạy |
| FR-03 | Đăng ký, quản lý tài khoản | 2 | AUTH-01..03 | Username trùng/sai, tài khoản còn sau restart |
| FR-04 | Đăng nhập, quản lý phiên | 2 | AUTH-04..07 | Sai mật khẩu, session trùng, logout/reconnect |
| FR-05 | Kiểm soát quyền truy cập | 1 | ACL-01..04 | Bị từ chối theo actor/tài nguyên, không đổi DB |
| FR-06 | Chế độ luyện tập | 1 | PRA-01..03 | Đủ preset, chấm đúng, hết giờ tự kết thúc |
| FR-07 | Tạo phòng | 2 | ROOM-01..02 | Owner/config/giới hạn và seed hợp lệ |
| FR-08 | Danh sách phòng | 1 | ROOM-03 | Trạng thái và thông tin công khai của tối đa 50 phòng mới nhất |
| FR-09 | Tham gia phòng | 2 | ROOM-04..06 | Chỉ WAITING, đúng capacity, không trùng/bận |
| FR-10 | Bắt đầu thi | 1 | EXAM-01..03 | Host start, cùng đề/deadline, server đẩy đề |
| FR-11 | Nộp bài | 3 | SUB-01..06 | Nộp sớm, tự chấm, retry, biên deadline |
| FR-12 | Xem kết quả | 1 | RES-01..03 | Đúng số câu đúng, đúng thời điểm và quyền |
| FR-13 | Ghi log | 1 | LOG-01..02 | Đủ sự kiện, đúng actor/request, không lộ secret |
| | **Tổng** | **20** | | |

## 3. Các ca kiểm thử

### Mạng, parser và I/O

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| NET-01 | Gửi một dòng từng byte, kể cả cắt giữa ký tự UTF-8 | Chỉ xử lý khi gặp `\n`; UTF-8 giữ nguyên |
| NET-02 | Gộp 3 dòng trong một lần gửi, dòng 3 còn thiếu `\n` | Hai lệnh đầu chạy đúng thứ tự; lệnh 3 đợi đủ dòng |
| NET-03 | Dòng dài hơn 512 byte; dòng rỗng; lệnh lạ; thiếu/thừa tham số; `\r\n` | Quá dài: `400 ... LINE_TOO_LONG` rồi đóng đúng kết nối đó. Các lỗi khác trả 400 và giữ kết nối |
| NET-04 | Client không đọc làm `send` của server trả thiếu/`EAGAIN`, sau đó đọc hết | Byte nhận được đúng thứ tự, không lặp/mất |
| IO-01 | Một client gửi dòng dở rồi im, client khác PING/login | Client khác tiếp tục bình thường |
| IO-02 | Client không đọc output, làm bộ đệm gửi vượt 256 KiB | Chỉ đóng client chậm, ghi log SLOW_CLIENT; client khác vẫn được phục vụ |
| IO-03 | Ngắt kết nối giữa dòng, ngắt ngay sau QUIT, ngắt khi đang đăng nhập | Không xử lý dòng dở; phiên được giải phóng; ô client được dùng lại |

### Tài khoản và quyền

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| AUTH-01 | Đăng ký hợp lệ, restart, login | Tài khoản tồn tại, DB không có plaintext password |
| AUTH-02 | Username 2/33 ký tự, chữ hoa; password 7/65 ký tự, đúng biên 8/64 | Từ chối sai, chấp nhận biên hợp lệ |
| AUTH-03 | Hai connection đăng ký cùng tên đồng thời | Chỉ một insert, một USERNAME_TAKEN |
| AUTH-04 | Sai password và username không có | Cùng INVALID_CREDENTIALS, không tạo session |
| AUTH-05 | Login lại tài khoản trên connection khác khi còn online | SESSION_EXISTS; không thay actor connection cũ |
| AUTH-06 | Logout hoặc close rồi login lại | Session cũ được giải phóng; hoạt động vẫn tồn tại |
| AUTH-07 | LOGIN khi đã đăng nhập, LOGOUT khi chưa đăng nhập, REGISTER khi đã đăng nhập | `409 CONFLICT ALREADY_LOGGED_IN` / `401 UNAUTHORIZED AUTH_REQUIRED`; phiên không đổi |
| ACL-01 | Khách gọi mọi op yêu cầu login | AUTH_REQUIRED; không thay dữ liệu |
| ACL-02 | Student hoặc người ngoài start phòng host | FORBIDDEN; phòng vẫn WAITING |
| ACL-03 | Đoán attempt_id khác để ATTEMPT_GET/ANSWER/SUBMIT/RESULT | Không đọc/sửa được bài hoặc điểm của người khác |
| ACL-04 | Thêm tham số thừa (ví dụ user_id) vào lệnh; student gọi ROOM_RESULTS | `400 BAD_REQUEST INVALID_ARGUMENT`; bảng điểm không bị lộ |

### Ngân hàng câu hỏi

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| QB-01 | Server khởi động với `--questions data/questions.sample.txt` | Đọc đủ số câu của file (ít nhất 50), nội dung UTF-8 giữ nguyên |
| QB-02 | File có lỗi ở dòng giữa: thiếu/thừa trường, ID sai/trùng, đáp án `E`/`a`, trường rỗng, quá 1024/256 byte | Server báo `line <n>: <lý do>` và không khởi động; biên 1024/256 byte được nhận |
| QB-03 | File câu hỏi không tồn tại hoặc không có câu nào | Server báo lỗi và không khởi động |
| QB-04 | Chọn n câu; thử n lớn hơn số câu trong ngân hàng | Đủ n câu không trùng; n quá lớn trả `QUESTION_BANK_INSUFFICIENT` |

### Luyện tập, phòng và thi

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| PRA-01 | Người dùng rảnh bắt đầu luyện tập | Đúng 10 câu/300 giây, không trùng, không có đáp án đúng trên đường truyền |
| PRA-02 | Fixture 10 câu: 6 đúng, 2 sai, 2 trống; submit | correct_count=6, question_count=10; kết quả công bố ngay |
| PRA-03 | Dùng bản server test có thời lượng 2 giây. Lưu 3 đáp án rồi để client im lặng, đồng thời thử một người offline | Chấm đúng bản lưu, EXPIRED và một event cho chủ bài online. Người offline xem lại sau đăng nhập. SUBMIT lặp trả cùng điểm |
| ROOM-01 | Tạo phòng count 0/51, duration 29/7201; thiếu câu; owner đang bận | Lỗi đúng, không tạo room dở; biên 1/50 và 30/7200 hợp lệ |
| ROOM-02 | Tạo tới giới hạn 32 phòng chưa kết thúc bằng 32 user; tạo thêm | LIMIT_EXCEEDED; room đã kết thúc không chiếm quota hoạt động |
| ROOM-03 | Tạo các phòng WAITING/RUNNING/FINISHED rồi ROOM_LIST | Đủ trạng thái, room_id giảm dần, tối đa 50 dòng; chỉ thông tin công khai |
| ROOM-04 | JOIN, JOIN lặp, LEAVE rồi JOIN lại trước start | Một membership; số lượng đúng; event đúng người nhận |
| ROOM-05 | JOIN khi RUNNING/FINISHED hoặc đủ 32 thí sinh | Từ chối, không thêm attempt/membership |
| ROOM-06 | Đang practice/member/owner rồi cố tạo hoạt động khác | ACTIVITY_CONFLICT; host không JOIN phòng mình |
| EXAM-01 | Owner start phòng rỗng, rồi có hai student và start lại | ROOM_EMPTY trước; sau đó một lần start thành công |
| EXAM-02 | Hai student online và một offline đã JOIN, host start | Ba attempt cùng snapshot/start/end; online nhận đề; offline login lấy đúng bài và thời gian còn lại |
| EXAM-03 | START lặp hoặc JOIN cạnh tranh với START | Không tạo bài hai lần; JOIN chỉ được tính nếu commit trước start |

### Đáp án, nộp bài và công bố kết quả

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| SUB-01 | ANSWER A, đổi B, xóa bằng `-`; question_id lạ/choice E | Bản lưu theo response SAVED; lỗi không đổi dữ liệu |
| SUB-02 | Lưu 3 câu, xóa 1 câu rồi SUBMIT | Chấm đúng 2 câu đã lưu, câu đã xóa tính trống |
| SUB-03 | SUBMIT hai lần; ngắt socket ngay sau SUBMIT rồi login lại và SUBMIT | Dòng FINAL như cũ, điểm/answers không đổi, không chốt hai lần |
| SUB-04 | Unit test với `now` = deadline-1 ms, deadline, deadline+1 ms; dòng chỉ hoàn chỉnh sau deadline | Chỉ thời điểm trước deadline được lưu/nộp; phần muộn không được lưu |
| SUB-05 | Một người nộp sớm, một người chỉ lưu đáp án, một người không làm gì | Đến deadline: SUBMITTED giữ điểm; ACTIVE thành EXPIRED; không làm được 0/total |
| SUB-06 | Mọi thí sinh nộp sớm; người đã nộp cố sửa; timer đến hạn | Phòng vẫn RUNNING đến deadline; sửa bị từ chối; tất cả nhận công bố |
| RES-01 | RESULT/ROOM_RESULTS trước deadline phòng, kể cả bài đã SUBMITTED | RESULT_NOT_AVAILABLE/ROOM_NOT_FINISHED, không lộ số câu đúng |
| RES-02 | Sau deadline, student xem điểm mình và host xem bảng điểm | Đúng số câu, đầy đủ thí sinh; người ngoài/student không lấy bảng điểm |
| RES-03 | Student offline lúc hết giờ rồi login, tìm lại bài đã kết thúc | Kết quả lấy được từ DB dù không nhận event trước đó |

### Lưu trữ, recovery và log

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| DATA-01 | Restart khi có tài khoản, room WAITING, room FINISHED và practice SUBMITTED | Tất cả dữ liệu này còn đúng; session phải login lại |
| DATA-02 | Kill khi room RUNNING có người đã nộp sớm và người ACTIVE; có practice ACTIVE | Sau khi khởi động lại, bài ACTIVE là ABORTED (correct `-1`); lịch sử đã công bố giữ nguyên |
| DATA-03 | Server chết giữa lúc ghi file, hoặc sau khi ghi nhưng trước ACK | File cũ còn nguyên nhờ ghi `.tmp` rồi `rename`; dữ liệu đã ghi bền vững, SUBMIT lặp không thay điểm |
| DATA-04 | Bỏ quyền ghi thư mục dữ liệu khi server đang chạy | Log `STORAGE_ERROR`, server vẫn phục vụ và chấm bài hết giờ; lần lưu sau khi có quyền ghi lại ghi bù toàn bộ |
| DATA-05 | Xóa một câu khỏi file câu hỏi rồi khởi động lại | Bài cũ hiển thị `(deleted)` cho câu đó và tính câu đó sai; server không lỗi |
| LOG-01 | Chạy đăng ký/login, create/join/start/submit/expire, permission denied, disconnect | Log có actor/tài nguyên/request/thời gian phù hợp, đủ luồng sự kiện |
| LOG-02 | Username/lệnh không hợp lệ, mật khẩu; gây lỗi log trong lúc thi | Mỗi sự kiện đúng một dòng, không có password/hash/đáp án; lỗi log được báo, server tiếp tục thi |

## 4. Đo tải và tài nguyên

Ưu tiên chạy lại LOAD-02 và demo nhiều client ở mục 5. LOAD-01, LOAD-03 và LOAD-04 là các phép đo mở rộng sau khi đã kiểm tra đủ 13 tiêu chí.

| ID | Kịch bản | Điều kiện đạt |
| --- | --- | --- |
| LOAD-01 | Một host + 32 student thi 50 câu; student lưu đáp án, list/GET xen kẽ, một client đọc chậm | p95 command nhỏ <200 ms; công bố kết thúc trong 1 giây sau deadline dưới tải này |
| LOAD-02 | Giữ 128 connection; thử connection thứ 129; đóng một connection rồi kết nối lại | Connection 129 nhận `503 BUSY LIMIT_EXCEEDED` rồi bị đóng; ô trống được dùng lại |
| LOAD-03 | Chạy nhiều register/login đồng thời trong lúc phòng thi hết giờ | Hết giờ vẫn được chốt trong 1 giây; PING của client khác vẫn nhanh |
| LOAD-04 | Lặp connect/login/practice/close bằng fixture/fake time trong thời gian dài | Không tăng số fd/buffer còn giữ qua mỗi vòng; sanitizer không có invalid access/use-after-free |

Ghi số liệu thật vào báo cáo sau khi chạy: CPU/RAM/OS/compiler/dependency, commit, số client, thời lượng, p50/p95/max, deadline lateness và lỗi. Đo response của command nhỏ tách khỏi lần gửi toàn bộ đề. Kịch bản localhost không được trình bày thành bảo đảm hiệu năng Internet.

## 5. Kịch bản demo 8-12 phút

Chuẩn bị một server, bốn cửa sổ client (host + ba student), seed đã validate và DB demo mới trong thư mục tạm. Cấu hình phòng demo 10 câu/60 giây.

1. Build/run; trình bày kiến trúc `poll()` nonblocking và giao thức text theo dòng (thử nhanh bằng `nc`). Chạy test chia/gộp dòng TCP để chứng minh phần không thấy được bằng CLI.
2. Đăng ký/login, thử username trùng và login sai. Khách thử lệnh phòng để thấy kiểm soát phiên.
3. Một student hoàn thành luyện tập, xem số câu đúng rồi trở về trạng thái rảnh.
4. Host tạo phòng; ba student list/JOIN. Student thử START bị từ chối; host START và tất cả online nhận đề ngay tại prompt.
5. Student A nộp sớm, chưa thấy điểm; thử nộp lại để chứng minh receipt bất biến. Student B lưu một số đáp án rồi để hết giờ. Student C ngắt kết nối, login lại, lấy bài và deadline còn lại.
6. Đến deadline, server tự công bố: A nhận kết quả dù nộp sớm; B được chấm đáp án đã lưu; C có thể lấy lại kết quả. Host xem bảng điểm; student thử xem bảng điểm bị từ chối.
7. Mở log đã lọc bí mật, đối chiếu actor/request/attempt. Restart sau khi phòng đã FINISHED để chứng minh tài khoản và kết quả được giữ.
8. Nếu đủ thời gian, dùng DB demo thứ hai minh họa restart giữa bài → ABORTED; nêu đây là chính sách khôi phục v1, không gọi là bài được 0 điểm.

## 6. Điều kiện bàn giao

- Tất cả FR-01..13 có test và bằng chứng; không chỉ đánh dấu đủ chức năng trên menu.
- Bộ kiểm thử chạy trên DB tạm, có timeout, dọn tiến trình/socket; không làm mất dữ liệu ngoài test.
- Gói mã nguồn gồm server/client C, Makefile, migration/seed, unit/integration tests, hướng dẫn và báo cáo kết quả thực tế.
- README và spec được cập nhật theo implementation cuối cùng; mọi khác biệt phải giải thích và cập nhật test liên quan.
- Chỉ đánh dấu M6 hoàn thành sau khi build, kiểm thử và demo đạt các tiêu chí bàn giao.
