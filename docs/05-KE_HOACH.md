# Kế hoạch thực hiện

## 1. Cách tổ chức

Đích là hoàn thành trọn vẹn rubric 20 điểm trên một server và nhiều client C, nghiệm thu trên Linux. Thực hiện theo thứ tự dưới đây; chưa triển khai GUI/TLS hay chức năng mở rộng trước khi bản đủ đề qua nghiệm thu.

Ước lượng cho **một người** đã có kiến thức C/socket cơ bản: khoảng 15-21 ngày làm việc tập trung, cộng 2-3 ngày dự phòng. Đây là ước lượng lập kế hoạch, không phải cam kết lịch hoặc thời gian đã sử dụng. Nếu làm bán thời gian thì phân bổ theo đầu việc/điều kiện hoàn thành, không ép theo ngày lịch. Chưa có deadline hoặc quy mô nhóm do người dùng cung cấp.

Luồng phụ thuộc chính:

```mermaid
flowchart LR
    M0[M0 / build + frame] --> M1[M1 / auth + session]
    M1 --> M2[M2 / practice]
    M2 --> M3[M3 / waiting room]
    M3 --> M4[M4 / room exam + grading]
    M4 --> M5[M5 / reconnect + persistence + log]
    M5 --> M6[M6 / hardening + demo]
```

Mỗi mốc tạo chương trình chạy được và kiểm tra điều kiện hoàn thành trước khi chuyển mốc. Log cơ bản, schema và xử lý lỗi được thêm từ đầu; M5 hoàn thiện chứ không dồn toàn bộ chúng về cuối.

## 2. Các mốc và đầu việc

### M0 - Nền tảng build, giao thức và I/O (2-3 ngày)

- P0-01: Tạo skeleton C, Makefile, include/src/tests, flags cảnh báo, ignore binary/DB/log/runtime. Xác nhận dependency thực tế và ghi hướng dẫn cài đặt.
- P0-02: Viết migration schema ban đầu, repository wrapper, transaction helper và clock interface có fake clock.
- P0-03: Implement encoder/parser 4-byte length + JSON; kiểm tra kích thước, kiểu, duplicate key, độ sâu; tạo fixture dùng chung C/Python.
- P0-04: Server `poll()` nonblocking, connection lifecycle, output queue/offset, PING/QUIT, giới hạn/fairness/timeouts và log kết nối.
- P0-05: Client CLI kết nối, poll stdin/socket, dispatch response/event; test chia/gộp frame, gửi thiếu và client chậm.

**Hoàn thành khi:** hai client trao đổi PING độc lập; frame chia byte/gộp được xử lý đúng; đóng một client không ảnh hưởng client khác; sanitizer không báo lỗi parser. Chứng minh nền tảng FR-01/02.

### M1 - Tài khoản, phiên và quyền (2-3 ngày)

- P1-01: REGISTER/LOGIN/LOGOUT, validation, salt/hash, worker pool + completion pipe, ràng buộc username DB.
- P1-02: Session map theo connection_id, một phiên/tài khoản, auth pending, cleanup sau disconnect/job hoàn thành muộn.
- P1-03: Middleware AUTH_REQUIRED và helper quyền sở hữu; lỗi thống nhất, không tin actor client.
- P1-04: Log auth thành công/thất bại có redaction; benchmark chi phí hash và queue khi mạng đang có PING.

**Hoàn thành khi:** đăng ký rồi restart vẫn login được; sai password/username trùng bị từ chối; logout/đóng connection giải phóng phiên; hai đăng ký cùng tên chỉ một thành công; auth load không dừng event loop. FR-03/04 và phần nền FR-05.

### M2 - Một luồng luyện tập hoàn chỉnh (2-3 ngày)

- P2-01: Import/validate ngân hàng câu hỏi và fixture ít nhất 50 câu; chọn đề không lặp, snapshot server-side.
- P2-02: PRACTICE_START, ATTEMPT_LIST/GET, ANSWER_SET, ATTEMPT_SUBMIT, RESULT_GET.
- P2-03: Timer monotonic, full snapshot khi submit, tự chấm khi hết giờ, retry submit trả receipt cũ.
- P2-04: CLI hiển thị đề, đáp án nháp/đã ACK, countdown và kết quả; kiểm thử đáp án đúng/sai/trống.

**Hoàn thành khi:** client luyện tập từ login đến kết quả; submit sớm, hết giờ không thao tác, mất ACK rồi retry đều đúng; không có correct_choice trong wire payload. FR-06 và phần FR-11.

### M3 - Phòng chờ và điều khiển chủ phòng (2 ngày)

- P3-01: ROOM_CREATE/LIST/GET/JOIN/LEAVE, phân trang và giới hạn phòng/thí sinh.
- P3-02: Một hoạt động/account, chủ phòng không thi phòng mình, JOIN lặp và trạng thái WAITING.
- P3-03: ROOM_UPDATED, danh sách thành viên/online đúng quyền, CLI cho host và student.
- P3-04: Transaction cạnh tranh JOIN/START, kiểm tra owner và ngân hàng ở thời điểm start; chuẩn bị dữ liệu snapshot.

**Hoàn thành khi:** host tạo phòng; hai student nhìn thấy và tham gia; người ngoài không start; không lộ thông tin riêng; đầy phòng/đang bận bị từ chối. FR-07/08/09 và FR-05 theo tài nguyên.

### M4 - Thi phòng, đồng hồ chung và kết quả (3-4 ngày)

- P4-01: ROOM_START nguyên tử: chốt membership, cùng đề và deadline, tạo attempt cho cả người đang offline, gửi EXAM_STARTED.
- P4-02: Dùng chung service answer/submit/grading với luyện tập, bổ sung quy tắc che điểm khi RUNNING.
- P4-03: Kết thúc cả phòng trong transaction; phát RESULT_AVAILABLE cho cả người đã nộp và ROOM_FINISHED.
- P4-04: ROOM_RESULTS đúng quyền, bảng điểm host, student chỉ xem điểm mình; CLI nhận event trong lúc đang nhập lệnh.
- P4-05: Test đồng thời nhiều thí sinh: người nộp sớm, người hết giờ, người offline, người cố nộp muộn.

**Hoàn thành khi:** một host và ít nhất ba student hoàn thành cùng kỳ thi, một người submit lặp không đổi điểm; không JOIN mới khi RUNNING; chưa đến deadline không xem điểm được. FR-10/11/12 đầy đủ.

### M5 - Khôi phục kết nối, dữ liệu và log (2-3 ngày)

- P5-01: LOGIN active_context, lấy lại phòng/bài/đáp án đã ACK; kết quả người offline xem được sau khi login.
- P5-02: Recovery transaction cho server restart: ABORTED bài bị gián đoạn, giữ room chờ và lịch sử đã công bố.
- P5-03: Hoàn thiện audit event, error paths, queue overflow, frame/heartbeat timeout, lỗi DB/log.
- P5-04: Kiểm tra commit-before-ACK, rollback đồng bộ cache, không giữ secret hoặc tài nguyên khi đóng connection.

**Hoàn thành khi:** kill/restart không làm mất tài khoản/kết quả đã commit; bài đang thi bị ghi ABORTED đúng spec; không tạo điểm 0 giả; log đủ truy vết và không có password/hash. FR-13 và các yêu cầu bền vững.

### M6 - Nghiệm thu, đo tải và đóng gói (2-3 ngày)

- P6-01: Chạy ma trận kiểm thử toàn bộ rubric và ca biên trong [spec kiểm thử](06-KIEM_THU_VA_DEMO.md).
- P6-02: Đo 32 client đang thi, deadline latency, p95 command nhỏ; giữ 128 connection; auth queue và slow consumer; ghi cấu hình máy/kết quả.
- P6-03: Chạy sanitizer và kiểm tra rò tài nguyên; sửa lỗi tìm thấy, chỉ chạy lại phần ảnh hưởng và bộ smoke cuối.
- P6-04: Viết README cài/build/run, config, ví dụ giao thức, cách reset dữ liệu demo trong thư mục tạm; chuẩn bị dữ liệu và script demo.
- P6-05: Ghi báo cáo thiết kế bám chương 2/3/4 lecture notes, lựa chọn I/O, framing, phiên/quyền, transaction và kết quả kiểm thử thực tế.

**Hoàn thành khi:** đủ 13 tiêu chí có bằng chứng pass, build sạch trên Linux, demo lặp lại được, tài liệu khớp implementation và mọi hạn chế thực tế được ghi rõ.

## 3. Giao diện build và chạy

M0 đã cung cấp các lệnh build, kiểm thử và chạy server/client bên dưới. Cách cài dependency nằm trong [README](../README.md). Lệnh import dự kiến bổ sung ở M2.

```bash
make
make test
make test-integration
make test-sanitize
./bin/quiz_server --host 127.0.0.1 --port 5500 --db ./runtime/quiz.db --log ./runtime/server.jsonl
./bin/quiz_server --db ./runtime/quiz.db --import-questions ./data/questions.sample.json
./bin/quiz_client 127.0.0.1 5500
```

`--import-questions` là chế độ offline: import/commit rồi thoát, không đồng thời listen; không chạy cùng server đang dùng DB. Chỉ bind LAN khi người thực hiện chủ động đổi `--host`; default dùng localhost cho phát triển.

Test phải tự tạo DB/log trong thư mục tạm, không ghi đè dữ liệu demo/người dùng. Reset demo chỉ tác động đường dẫn tạm do script tạo và hiển thị rõ.

## 4. Rủi ro và việc xử lý

| Rủi ro | Biện pháp trong kế hoạch |
| --- | --- |
| Hiểu TCP như thông điệp, demo chạy nhưng fail khi chia/gộp | Làm frame parser và test ở M0 trước nghiệp vụ |
| Client chờ input nên không nhận được đề/kết quả | Poll socket + stdin từ M0, demo event khi prompt đang mở |
| Sai điểm ở sát deadline hoặc nộp hai lần | Clock inject, server quyết định thời gian, transaction và status terminal ở M2/M4 |
| Hash/DB làm trễ cả phòng | Hash worker từ M1, transaction nhỏ; đo deadline và storage latency ở M6 |
| Phạm vi vượt thời gian | Hoàn thành CLI/TCP đủ điểm trước, giữ GUI/TLS ngoài v1 |
| Seed quá ít hoặc snapshot vượt frame | Validate seed và encoded size trước start ở M2/M4 |
| Điểm bị lộ khi submit sớm | Serializer riêng cho receipt/view/result, test wire payload ở M2/M4 |
| Restart làm kỳ thi có kết quả không công bằng | Recovery ABORTED rõ ràng ở M5; không tự suy diễn phục hồi đồng hồ |

## 5. Cách tiếp tục ở phiên làm việc sau

Đọc README, đề bài, các quyết định A/ADR và mốc hiện tại trước khi code. Tiếp theo là **M2/P2-01** để nạp và kiểm tra ngân hàng câu hỏi. Sau mỗi mốc, cập nhật bảng tiến độ bằng kết quả chạy thực tế và đường dẫn kiểm thử.

| Mốc | Trạng thái | Bằng chứng |
| --- | --- | --- |
| M0 | Hoàn thành | Build sạch, 2 bộ unit test C và 13 ca tích hợp qua TCP đều đạt ở bản thường và bản ASan/UBSan. Xem [kết quả M0](06-KIEM_THU_VA_DEMO.md#kết-quả-m0). |
| M1 | Hoàn thành | Đăng ký, đăng nhập, đăng xuất, một phiên mỗi tài khoản và kiểm tra đăng nhập ở server. 3 bộ unit test C và 24 ca tích hợp qua TCP đạt ở bản thường và bản ASan/UBSan. Xem [kết quả M1](06-KIEM_THU_VA_DEMO.md#kết-quả-m1). |
| M2 | Chưa bắt đầu | — |
| M3 | Chưa bắt đầu | — |
| M4 | Chưa bắt đầu | — |
| M5 | Chưa bắt đầu | — |
| M6 | Chưa bắt đầu | — |
