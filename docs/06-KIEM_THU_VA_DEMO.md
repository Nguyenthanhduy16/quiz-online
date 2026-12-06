# Kế hoạch kiểm thử và demo

## 1. Trạng thái và môi trường

Ma trận bên dưới mô tả kiểm thử cho M0–M6. Kết quả chạy được ghi theo từng mốc.

- Unit test C cho frame/parser, validation, grading và state/deadline với fake clock.
- Integration test Python stdlib làm client TCP theo đúng spec; tự build/chạy server, chọn port trống và tạo DB/log tạm.
- Smoke test bằng client CLI thật để kiểm tra giao diện nhận event; không chỉ chứng minh server qua client Python.
- Test concurrency đồng bộ bằng barrier/event hoặc polling có timeout, tránh phụ thuộc `sleep` ngẫu nhiên. Deadline biên kiểm tra bằng fake clock; integration dùng thời lượng hợp lệ ngắn nhất 30 giây.
- Mọi trường hợp phải xác nhận response, state DB phù hợp và không ảnh hưởng session/client khác khi có lỗi.

### Kết quả M0

- Build sạch trên Ubuntu 24.04 với GCC 13.3.0, cJSON 1.7.17 và SQLite 3.45.1.
- `make test` đạt cả hai bộ C. [Bộ framing](../tests/unit/test_frame.c) kiểm tra NET-01 đến NET-04, ghi từng phần, `EINTR`, `EAGAIN` và biên timeout bằng đồng hồ giả. [Bộ SQLite](../tests/unit/test_repository.c) kiểm tra migration nguyên tử, rollback, khóa ngoại và dữ liệu qua lần mở lại.
- `make test-integration` đạt 13 ca. [Bộ TCP](../tests/integration/test_transport.py) bao gồm hai client PING độc lập, frame chia/gộp, UTF-8, ngắt giữa frame, frame dở quá 10 giây, client đọc chậm, giới hạn 128 kết nối và CLI nhận sự kiện khi stdin đang chờ. C và Python dùng chung [fixture giao thức](../tests/fixtures/protocol.ndjson).
- `make test-sanitize` đạt cả hai bộ unit test và 13 ca tích hợp với ASan/UBSan. Các kịch bản thi đầy đủ và đo độ trễ dưới tải nằm ở những mốc sau.

### Kết quả M1

- Ubuntu 24.04, GCC 13.3.0, cJSON 1.7.17, SQLite 3.45.1 và libcrypto 3.0.13. `make test` đạt 3 bộ C; `make test-integration` đạt 24 ca TCP gồm 13 ca M0 và 11 ca M1. `make test-sanitize` đạt cùng số ca với ASan/UBSan.
- [Bộ kiểm thử xác thực](../tests/integration/test_auth.py) chạy các ca tài khoản và phiên của AUTH-01–AUTH-07, ACL-01, trường actor lạ trong payload auth, log xác thực và lỗi `STORAGE_BUSY`. Kiểm thử CLI dùng cả đầu vào pipe và terminal ảo để xác nhận ẩn mật khẩu và khôi phục echo sau Ctrl+C. [Bộ kiểm thử phiên](../tests/unit/test_session.c) dùng đồng hồ giả cho deadline idle. Đo riêng qua TCP xác nhận server đóng kết nối khách sau 60 giây và phiên đăng nhập sau 120 giây không hoạt động.
- Đo một lượt trên Intel Core i5-12500H, bản build `-O2`, TCP localhost. 12 lần LOGIN tuần tự với PBKDF2-HMAC-SHA256 600.000 vòng có trung vị 118,26 ms và khoảng 116,34–120,63 ms, tính cả truyền và xử lý request. Khi 48 client gửi LOGIN sai đồng thời, 34 request chạy qua worker và 14 nhận `SERVER_BUSY`. Trên một kết nối khác, 102 PING gửi cách nhau khoảng 20 ms trong lúc xử lý tải có p95 0,23 ms và tối đa 0,50 ms.

## 2. Ma trận tiêu chí chấm điểm

| FR | Tiêu chí | Điểm | Test chính | Bằng chứng nghiệm thu cần có |
| --- | --- | ---: | --- | --- |
| FR-01 | Xử lý truyền dòng | 1 | NET-01..04 | Frame chia/gộp, UTF-8 và partial send đúng |
| FR-02 | Cơ chế vào/ra socket server | 2 | IO-01..04, LOAD-01 | Nhiều client, slow consumer, timer vẫn chạy |
| FR-03 | Đăng ký, quản lý tài khoản | 2 | AUTH-01..03 | Username trùng/sai, tài khoản còn sau restart |
| FR-04 | Đăng nhập, quản lý phiên | 2 | AUTH-04..07 | Sai mật khẩu, session trùng, logout/reconnect |
| FR-05 | Kiểm soát quyền truy cập | 1 | ACL-01..04 | Bị từ chối theo actor/tài nguyên, không đổi DB |
| FR-06 | Chế độ luyện tập | 1 | PRA-01..03 | Đủ preset, chấm đúng, hết giờ tự kết thúc |
| FR-07 | Tạo phòng | 2 | ROOM-01..02 | Owner/config/giới hạn và seed hợp lệ |
| FR-08 | Danh sách phòng | 1 | ROOM-03 | Có đúng trạng thái, phân trang, không lộ dữ liệu |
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
| NET-01 | Chia header 1+1+2 byte, body từng byte/nhiều chunk, kể cả cắt giữa ký tự UTF-8 | Chỉ dispatch khi đủ frame; UTF-8 giữ nguyên |
| NET-02 | Gộp 3 frame trong một write, frame 3 còn thiếu phần cuối | Hai command đầu chạy đúng thứ tự; command 3 đợi đủ |
| NET-03 | Header N=0, N=262145; JSON lỗi/duplicate key/depth quá 16/UTF-8 hỏng | Đóng đúng connection theo protocol; không crash/cấp phát vô hạn |
| NET-04 | Unit test transport với adapter `send` giả trả số byte ngắn, EINTR, EAGAIN rồi thành công; integration giảm socket buffer | Byte output cuối giống frame gốc, không lặp/mất byte |
| IO-01 | Một client gửi frame dở rồi im, client khác PING/login | Client khác tiếp tục; frame dở bị đóng sau 10 giây |
| IO-02 | Client không đọc output, làm queue vượt 1 MiB | Chỉ đóng slow consumer, state bài còn; client khác nhận kết quả |
| IO-03 | Gửi nhiều frame liên tục từ một client; client khác thao tác và có timer sắp hết | Budget/fairness có hiệu lực, timer không bị đói |
| IO-04 | Disconnect/EOF/error giữa header/body; tái dùng fd khi auth job cũ hoàn thành | Không dispatch frame dở; job cũ không gắn vào connection mới |

### Tài khoản và quyền

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| AUTH-01 | Đăng ký hợp lệ, restart, login | Tài khoản tồn tại, DB không có plaintext password |
| AUTH-02 | Username 2/33 ký tự, chữ hoa/khoảng trắng; password 7/129 byte, đúng biên 8/128 | Từ chối sai, chấp nhận biên hợp lệ; không trim password |
| AUTH-03 | Hai connection đăng ký cùng tên đồng thời | Chỉ một insert, một USERNAME_TAKEN |
| AUTH-04 | Sai password và username không có | Cùng INVALID_CREDENTIALS, không tạo session |
| AUTH-05 | Login lại tài khoản trên connection khác khi còn online | SESSION_EXISTS; không thay actor connection cũ |
| AUTH-06 | Logout hoặc close rồi login lại | Session cũ được giải phóng; hoạt động vẫn tồn tại |
| AUTH-07 | Job auth đầy, command khi AUTH_PENDING, heartbeat timeout | SERVER_BUSY/AUTH_PENDING đúng; không chặn PING/timer, cleanup an toàn |
| ACL-01 | Khách gọi mọi op yêu cầu login | AUTH_REQUIRED; không thay dữ liệu |
| ACL-02 | Student hoặc người ngoài start phòng host | FORBIDDEN; phòng vẫn WAITING |
| ACL-03 | Đoán attempt_id khác để GET/ANSWER_SET/SUBMIT/RESULT_GET | Không đọc/sửa được bài hoặc điểm của người khác |
| ACL-04 | Chèn user_id/owner_id vào payload; người ngoài ROOM_GET phòng RUNNING; student ROOM_RESULTS | Trường lạ bị từ chối; thông tin/bảng điểm riêng không bị lộ |

### Luyện tập, phòng và thi

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| PRA-01 | Người dùng rảnh bắt đầu luyện tập | Đúng 10 câu/300 giây, không trùng, không có correct_choice trên wire |
| PRA-02 | Fixture 10 câu: 6 đúng, 2 sai, 2 trống; submit | correct_count=6, question_count=10; kết quả công bố ngay |
| PRA-03 | Hết giờ khi client không gửi thêm lệnh, đã ACK 3 đáp án | Chấm đúng bản lưu, EXPIRED và event; không cần request kích hoạt timer |
| ROOM-01 | Tạo phòng count 0/51, duration 29/7201; thiếu câu; owner đang bận | Lỗi đúng, không tạo room dở; biên 1/50 và 30/7200 hợp lệ |
| ROOM-02 | Tạo tới giới hạn 32 phòng chưa kết thúc bằng 32 user; tạo thêm | LIMIT_EXCEEDED; room đã kết thúc không chiếm quota hoạt động |
| ROOM-03 | Tạo các phòng WAITING/RUNNING/FINISHED rồi list nhiều trang | Thứ tự ổn định nếu không có insert mới, next_offset đúng; chỉ metadata công khai |
| ROOM-04 | JOIN, JOIN lặp, LEAVE rồi JOIN lại trước start | Một membership; số lượng đúng; event đúng người nhận |
| ROOM-05 | JOIN khi RUNNING/FINISHED hoặc đủ 32 thí sinh | Từ chối, không thêm attempt/membership |
| ROOM-06 | Đang practice/member/owner rồi cố tạo hoạt động khác | ACTIVITY_CONFLICT; host không JOIN phòng mình |
| EXAM-01 | Owner start phòng rỗng, rồi có hai student và start lại | ROOM_EMPTY trước; sau đó một lần start thành công |
| EXAM-02 | Hai student online và một offline đã JOIN, host start | Ba attempt cùng snapshot/start/end; online nhận đề; offline login lấy đúng bài và thời gian còn lại |
| EXAM-03 | START lặp hoặc JOIN cạnh tranh với START | Không tạo bài hai lần; JOIN chỉ được tính nếu commit trước start |

### Đáp án, nộp bài và công bố kết quả

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| SUB-01 | ANSWER_SET A, đổi B, xóa null; ID lạ/choice E | Bản lưu theo ACK; lỗi không đổi dữ liệu |
| SUB-02 | Đã lưu nhiều câu, submit full answers bỏ bớt một câu | Bản cuối thay toàn bộ, câu bị bỏ tính trống; không merge nhầm |
| SUB-03 | Submit hai lần với ID mới và payload khác; ngắt socket ngay sau submit rồi reconnect retry | Receipt/status cũ, điểm/answers không đổi, không chốt hai lần |
| SUB-04 | Fake clock tại deadline-1 ms, deadline, deadline+1 ms; frame chỉ hoàn chỉnh sau deadline | Chỉ thời điểm trước deadline được nộp; phần muộn không được lưu |
| SUB-05 | Một người nộp sớm, một người chỉ lưu đáp án, một người không làm gì | Đến deadline: SUBMITTED giữ điểm; ACTIVE thành EXPIRED; không làm được 0/total |
| SUB-06 | Mọi thí sinh nộp sớm; người đã nộp cố sửa; timer đến hạn | Phòng vẫn RUNNING đến deadline; sửa bị từ chối; tất cả nhận công bố |
| RES-01 | RESULT_GET/ROOM_RESULTS trước deadline phòng, kể cả bài đã SUBMITTED | RESULT_NOT_AVAILABLE/ROOM_NOT_FINISHED, wire không có correct_count |
| RES-02 | Sau deadline, student xem điểm mình và host xem bảng điểm | Đúng số câu, đầy đủ thí sinh; người ngoài/student không lấy bảng điểm |
| RES-03 | Student offline lúc hết giờ rồi login, tìm lại bài đã kết thúc | Kết quả lấy được từ DB dù không nhận event trước đó |

### Lưu trữ, recovery và log

| ID | Cách kiểm tra | Kỳ vọng |
| --- | --- | --- |
| DATA-01 | Restart khi có tài khoản, room WAITING, room FINISHED và practice SUBMITTED | Tất cả dữ liệu này còn đúng; session phải login lại |
| DATA-02 | Kill khi room RUNNING có người đã nộp sớm và người ACTIVE; có practice ACTIVE | Sau recovery toàn bộ bài phòng bị gián đoạn và practice ACTIVE là ABORTED, correct_count null; lịch sử đã công bố giữ nguyên |
| DATA-03 | Fault injection trước commit và sau commit/trước ACK của start/answer/submit | Trước commit không có state dở; sau commit state bền vững, retry không thay điểm |
| DATA-04 | Giữ write lock DB hoặc giả lỗi đĩa tại commit | STORAGE_BUSY/ERROR, không ACK giả; timer vẫn từ chối input muộn; finalize được retry khi storage hồi phục |
| DATA-05 | Sửa nội dung/correct_choice ngân hàng sau khi tạo snapshot | Bài đang thi và lịch sử chấm theo snapshot ban đầu |
| LOG-01 | Chạy đăng ký/login, create/join/start/submit/expire, permission denied, disconnect | Log có actor/tài nguyên/request/thời gian phù hợp, đủ luồng sự kiện |
| LOG-02 | Input chứa newline/secret, gây lỗi log trong lúc thi | Mỗi dòng JSON hợp lệ, không có password/hash/đáp án; lỗi log được báo, server tiếp tục thi |

## 4. Đo tải và tài nguyên

| ID | Kịch bản | Điều kiện đạt |
| --- | --- | --- |
| LOAD-01 | Một host + 32 student thi 50 câu; student lưu đáp án, list/GET xen kẽ, một slow reader | p95 command nhỏ <200 ms; công bố kết thúc trong 500 ms sau deadline dưới tải này |
| LOAD-02 | Giữ 128 connection có heartbeat; thử connection thứ 129 | Không vượt giới hạn/bộ nhớ tăng vô hạn; từ chối connection thêm |
| LOAD-03 | Chạy nhiều register/login đồng thời trong lúc phòng thi hết giờ | Worker queue bounded, deadline không bị chặn bởi hash; báo quá tải đúng |
| LOAD-04 | Lặp connect/login/practice/close bằng fixture/fake time trong thời gian dài | Không tăng số fd/buffer còn giữ qua mỗi vòng; sanitizer không có invalid access/use-after-free |

Ghi số liệu thật vào báo cáo sau khi chạy: CPU/RAM/OS/compiler/dependency, commit, số client, thời lượng, p50/p95/max, deadline lateness và lỗi. Đo response của command nhỏ tách khỏi frame đề thi lớn và hash auth. Kịch bản localhost không được trình bày thành bảo đảm hiệu năng Internet.

## 5. Kịch bản demo 8-12 phút

Chuẩn bị một server, bốn cửa sổ client (host + ba student), seed đã validate và DB demo mới trong thư mục tạm. Cấu hình phòng demo 10 câu/60 giây.

1. Build/run; trình bày kiến trúc `poll()` nonblocking và định dạng frame. Chạy test chia/gộp TCP để chứng minh phần không thấy được bằng CLI.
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
