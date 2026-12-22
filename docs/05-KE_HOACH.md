# Kế hoạch thực hiện

## 1. Cách tổ chức

Đích là hoàn thành trọn vẹn rubric 20 điểm trên một server và nhiều client C, nghiệm thu trên Linux. Thực hiện theo thứ tự dưới đây; chưa triển khai GUI/TLS hay chức năng mở rộng trước khi bản đủ đề qua nghiệm thu.

Ưu tiên một luồng demo chạy được cho từng tiêu chí trong [đề bài](../DE_BAI.md). Mỗi lệnh đi từ `handle_command` đến `handle_<lệnh>`, kiểm tra tham số và quyền trên các mảng trong `server_t`, sửa mảng, gọi `save_data()` ghi file rồi trả lời bằng `reply`. Dùng struct, mảng và vòng lặp như bài thực hành.

- Dùng chung `ANSWER`, `SUBMIT` và `finalize_attempt` cho luyện tập và thi phòng. Phần riêng của phòng là chọn đề chung, quản lý thành viên, thời điểm kết thúc và công bố điểm.
- Mọi dữ liệu nằm trong RAM (mảng user, bài, phòng) và được ghi ra `users.txt`, `attempts.txt`, `rooms.txt` sau mỗi thay đổi. Hạn giờ là trường `deadline_ms` của bài, chỉ có trong RAM. Client chỉ chuyển tiếp, mọi xử lý ở server.
- Giữ các lệnh P2-02 đã có. Khi mất kết nối, người dùng có thể đăng nhập lại và gọi `ATTEMPT_LIST`, `ATTEMPT_GET` hoặc `RESULT` bằng tay.

Luồng phụ thuộc chính:

```mermaid
flowchart LR
    M0[M0 / build + truyền dòng] --> M1[M1 / auth + session]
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
- P0-02: Định dạng file dữ liệu và `storage.c` (đọc lúc khởi động, ghi lại cả file sau mỗi thay đổi).
- P0-03: `line_buffer`: gom byte, tách dòng theo `\n`, giới hạn 512 byte; unit test chia/gộp dòng.
- P0-04: Server `poll()` nonblocking, mảng `client_t`, bộ đệm gửi 256 KiB, PING/QUIT, giới hạn 128 kết nối và log kết nối.
- P0-05: Client CLI kết nối, poll stdin/socket, in response/event; test chia/gộp dòng, gửi thiếu và client chậm.

**Hoàn thành khi:** hai client trao đổi PING độc lập; dòng bị chia byte/gộp được xử lý đúng; đóng một client không ảnh hưởng client khác; sanitizer không báo lỗi. Chứng minh nền tảng FR-01/02.

### M1 - Tài khoản, phiên và quyền (2-3 ngày)

- P1-01: REGISTER/LOGIN/LOGOUT, kiểm tra username/password, PBKDF2 có salt, ràng buộc username UNIQUE trong DB.
- P1-02: Phiên là `user_id` trong `client_t`, một phiên/tài khoản, giải phóng khi logout/đóng kết nối.
- P1-03: Kiểm tra `401 UNAUTHORIZED AUTH_REQUIRED` cho mọi lệnh cần đăng nhập; không nhận user_id từ client.
- P1-04: Log auth thành công/thất bại, không ghi mật khẩu.

**Hoàn thành khi:** đăng ký rồi restart vẫn login được; sai password/username trùng bị từ chối; logout/đóng connection giải phóng phiên; hai đăng ký cùng tên chỉ một thành công. FR-03/04 và phần nền FR-05.

### M2 - Một luồng luyện tập hoàn chỉnh (2-3 ngày)

- P2-01: Đọc/kiểm tra file câu hỏi lúc khởi động và fixture ít nhất 50 câu; chọn đề không lặp ở server.
- P2-02: PRACTICE, ATTEMPT_LIST/GET, ANSWER, SUBMIT, RESULT.
- P2-03: Timer monotonic, tự chấm khi hết giờ, gửi lại SUBMIT trả dòng FINAL cũ.
- P2-04: CLI in mã bài, thời gian còn lại khi nhận đề, mã câu, lựa chọn A–D, xác nhận lưu và điểm. Người dùng gõ lệnh trực tiếp. Kiểm thử đáp án đúng, sai và bỏ trống.

**Hoàn thành khi:** client luyện tập từ login đến kết quả; submit sớm, hết giờ không thao tác, mất response rồi gửi lại đều đúng; không có đáp án đúng trên đường truyền. FR-06 và phần FR-11.

### M3 - Phòng chờ và điều khiển chủ phòng (2 ngày)

- P3-01: ROOM_CREATE/LIST/JOIN/LEAVE và giới hạn phòng/thí sinh.
- P3-02: Một hoạt động/account, chủ phòng không thi phòng mình, JOIN lặp và trạng thái WAITING.
- P3-03: EVENT ROOM_UPDATED đúng người nhận, CLI cho host và student.
- P3-04: Kiểm tra quyền chủ phòng và trạng thái WAITING. Kiểm thử JOIN ngay trước và sau START ở M4 khi đã có cả hai lệnh.

**Hoàn thành khi:** host tạo phòng; hai student nhìn thấy và tham gia; người ngoài không start; không lộ thông tin riêng; đầy phòng/đang bận bị từ chối. FR-07/08/09 và FR-05 theo tài nguyên.

### M4 - Thi phòng, đồng hồ chung và kết quả (3-4 ngày)

- P4-01: ROOM_START nguyên tử: chốt membership, cùng đề và deadline, tạo attempt cho cả người đang offline, gửi EXAM_STARTED.
- P4-02: Dùng lại các hàm lưu đáp án và chấm bài của M2. Nộp sớm trả PENDING. Giữ hạn giờ của phòng kể cả khi mọi người đã nộp.
- P4-03: Đến hạn, chấm các bài còn ACTIVE và chuyển phòng sang FINISHED rồi ghi file. Sau đó gửi EVENT RESULT riêng cho từng thí sinh online, kể cả người nộp sớm, rồi gửi EVENT ROOM_FINISHED.
- P4-04: ROOM_RESULTS đúng quyền, bảng điểm host, student chỉ xem điểm mình; CLI nhận event trong lúc đang nhập lệnh.
- P4-05: Test đồng thời nhiều thí sinh: người nộp sớm, người hết giờ, người offline, người cố nộp muộn.

**Hoàn thành khi:** một host và ít nhất ba student hoàn thành cùng kỳ thi, một người submit lặp không đổi điểm; không JOIN mới khi RUNNING; chưa đến deadline không xem điểm được. FR-10/11/12 đầy đủ.

### M5 - Khôi phục kết nối, dữ liệu và log (2-3 ngày)

- P5-01: Sau khi login lại, ATTEMPT_LIST/ATTEMPT_GET lấy lại bài và đáp án đã lưu; kết quả người offline xem được sau khi login.
- P5-02: Khôi phục khi server restart: ABORTED bài bị gián đoạn, giữ room chờ và lịch sử đã công bố.
- P5-03: Hoàn thiện log sự kiện, đường lỗi, client chậm, lỗi DB/log.
- P5-04: Phản hồi theo quy ước lưu file ở [đặc tả dữ liệu](04-DU_LIEU.md#5-lưu-và-lỗi-ghi-file) (ghi `.tmp` rồi `rename`; ghi lỗi thì log `STORAGE_ERROR` và vẫn phục vụ). Kiểm tra giải phóng phiên và bộ đệm khi đóng kết nối.

**Hoàn thành khi:** kill/restart không làm mất tài khoản/kết quả đã commit; bài đang thi bị ghi ABORTED đúng spec; không tạo điểm 0 giả; log đủ truy vết và không có password/hash. FR-13 và các yêu cầu bền vững.

### M6 - Nghiệm thu, đo tải và đóng gói (2-3 ngày)

- P6-01: Chạy ma trận kiểm thử toàn bộ rubric và ca biên trong [spec kiểm thử](06-KIEM_THU_VA_DEMO.md).
- P6-02: Chạy lại kiểm thử giới hạn kết nối và client chậm. Đo tải 32 thí sinh và p95 nếu còn thời gian sau demo đủ 13 tiêu chí.
- P6-03: Chạy sanitizer và kiểm tra rò tài nguyên; sửa lỗi tìm thấy, chỉ chạy lại phần ảnh hưởng và bộ smoke cuối.
- P6-04: Viết README cài/build/run, config, ví dụ giao thức, cách reset dữ liệu demo trong thư mục tạm; chuẩn bị dữ liệu và script demo.
- P6-05: Ghi báo cáo thiết kế bám chương 2/3/4 lecture notes, lựa chọn I/O, truyền dòng, phiên/quyền, lưu file và kết quả kiểm thử thực tế.

**Hoàn thành khi:** đủ 13 tiêu chí có bằng chứng pass, build sạch trên Linux, demo lặp lại được, tài liệu khớp implementation và mọi hạn chế thực tế được ghi rõ.

## 3. Giao diện build và chạy

M0 đã cung cấp các lệnh build, kiểm thử và chạy server/client bên dưới. Cách cài dependency nằm trong [README](../README.md).

```bash
make
make test
make test-integration
make test-sanitize
./bin/quiz_server --host 127.0.0.1 --port 5500 --data ./runtime --questions ./data/questions.sample.txt
./bin/quiz_client 127.0.0.1 5500
```

Server đọc file câu hỏi mỗi lần khởi động; muốn đổi câu hỏi thì sửa file rồi chạy lại server. Chỉ bind LAN khi người thực hiện chủ động đổi `--host`; default dùng localhost cho phát triển.

Test phải tự tạo thư mục dữ liệu/log tạm, không ghi đè dữ liệu demo/người dùng. Reset demo chỉ tác động đường dẫn tạm do script tạo và hiển thị rõ.

## 4. Rủi ro và việc xử lý

| Rủi ro | Biện pháp trong kế hoạch |
| --- | --- |
| Hiểu TCP như thông điệp, demo chạy nhưng fail khi chia/gộp | Làm `line_buffer` và test ở M0 trước nghiệp vụ |
| Client chờ input nên không nhận được đề/kết quả | Poll socket + stdin từ M0, demo event khi prompt đang mở |
| Sai điểm ở sát deadline hoặc nộp hai lần | Hàm nghiệp vụ nhận `now` qua tham số, server quyết định thời gian và chỉ chốt bài một lần ở M2/M4 |
| Hash/ghi file làm trễ cả phòng | Dữ liệu nhỏ, mỗi lần ghi vài chục KB; kiểm tra tự chấm khi nhiều client cùng hoạt động |
| Phạm vi vượt thời gian | Hoàn thành CLI/TCP đủ điểm trước, giữ GUI/TLS ngoài v1 |
| File câu hỏi quá ít hoặc sai định dạng | Kiểm tra lúc khởi động, sai thì không chạy |
| Điểm bị lộ khi submit sớm | Dòng FINAL trả PENDING khi phòng chưa kết thúc, test ở M2/M4 |
| Restart làm kỳ thi có kết quả không công bằng | Recovery ABORTED rõ ràng ở M5; không tự suy diễn phục hồi đồng hồ |

## 5. Cách tiếp tục ở phiên làm việc sau

Đọc README, đề bài, các quyết định A/ADR và mốc hiện tại trước khi code. Tiếp theo là **M6**: chạy lại toàn bộ ma trận kiểm thử và `make test-sanitize` trên Linux (P6-01..03), hoàn thiện README, script demo và báo cáo (P6-04/05). Sau mỗi mốc, cập nhật bảng tiến độ bằng kết quả chạy thực tế và đường dẫn kiểm thử.

| Mốc | Trạng thái | Bằng chứng |
| --- | --- | --- |
| M0 | Hoàn thành (v2) | Viết lại theo giao thức text theo dòng và một luồng `poll()`. `make test` đạt 3 bộ C; 11 ca tích hợp truyền dòng/I/O đạt. Xem [kết quả M0/M1](06-KIEM_THU_VA_DEMO.md#kết-quả-m0-và-m1-v2). |
| M1 | Hoàn thành (v2) | Đăng ký, đăng nhập, đăng xuất, một phiên mỗi tài khoản, chặn khách ở mọi lệnh cần đăng nhập. 9 ca tích hợp tài khoản/phiên đạt. Xem [kết quả M0/M1](06-KIEM_THU_VA_DEMO.md#kết-quả-m0-và-m1-v2). |
| M2 | Hoàn thành (P2-01 đến P2-04) | P2-01: nạp/kiểm tra ngân hàng câu hỏi, fixture 60 câu, chọn đề không lặp, snapshot. P2-02: PRACTICE, ANSWER, SUBMIT, ATTEMPT_LIST/GET, RESULT, bảng deadline trong RAM, recovery practice ACTIVE khi khởi động. Xem [kết quả M2](06-KIEM_THU_VA_DEMO.md#kết-quả-m2p2-01). [P2-03](06-KIEM_THU_VA_DEMO.md#kết-quả-m2p2-03) tự chấm khi hết giờ, gửi EVENT RESULT và thử lại nếu SQLite ghi lỗi. [P2-04](06-KIEM_THU_VA_DEMO.md#kết-quả-m2p2-04) hiển thị đề, xác nhận lưu và kết quả trên terminal. |
| M3 | Hoàn thành phòng chờ | Tạo, liệt kê, tham gia, rời phòng, kiểm tra quyền và gửi cập nhật sĩ số. M3 kiểm tra điều kiện bắt đầu, M4 thực hiện chuyển trạng thái và phát đề. Xem [kết quả M3](06-KIEM_THU_VA_DEMO.md#kết-quả-m3). |
| Tối giản | Hoàn thành | Bỏ SQLite: dữ liệu trong mảng RAM, lưu `users.txt`/`attempts.txt`/`rooms.txt` bằng `storage.c`; đọc câu hỏi trực tiếp từ file (bỏ `--import-questions`); deadline nằm trong bài làm (bỏ bảng timer); gộp `rooms.c` vào `commands.c`; client chỉ chuyển tiếp, server nhận lệnh chữ thường và có `HELP`. Xem [kết quả tối giản](06-KIEM_THU_VA_DEMO.md#kết-quả-tối-giản-bỏ-sqlite). |
| M4 | Hoàn thành (P4-01 đến P4-05) | ROOM_START chốt đề và deadline cho mọi thí sinh, kể cả offline; nộp sớm trả PENDING; hết giờ chấm bài ACTIVE, chuyển FINISHED rồi gửi EVENT RESULT và ROOM_FINISHED; ROOM_RESULTS cho chủ phòng; restart hủy phòng đang thi. Xem [kết quả M4](06-KIEM_THU_VA_DEMO.md#kết-quả-m4). |
| M5 | Hoàn thành (P5-01 đến P5-04) | Thí sinh mất kết nối giữa giờ thi đăng nhập lại lấy bài kèm đáp án đã lưu, offline lúc hết giờ vẫn xem được điểm; restart giữ phòng chờ, thành viên, điểm đã công bố; câu bị xóa hiện `(deleted)`; ghi file lỗi giữ file cũ; log lệnh phòng thất bại có lệnh và mã phòng. Xem [kết quả M5](06-KIEM_THU_VA_DEMO.md#kết-quả-m5). |
| M6 | Chưa bắt đầu | — |
