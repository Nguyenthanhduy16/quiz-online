# Đặc tả dữ liệu và tính bền vững v1

## 1. Nguyên tắc

- SQLite là nguồn dữ liệu bền vững; session/kết nối/deadline monotonic nằm trong RAM. Không dùng fd làm khóa tài khoản hoặc bài thi.
- Bật foreign keys trên connection; dùng prepared statement và bind tham số, không ghép SQL từ input.
- DB chỉ do server truy cập; client không đọc trực tiếp DB hoặc file ngân hàng câu hỏi.
- Commit trước khi ACK thành công/phát event. ACK đáp án chỉ có nghĩa bền vững sau khi transaction thành công.
- Cấu hình SQLite mục tiêu: WAL, `synchronous=FULL`, busy timeout 20 ms. Kiểm tra giá trị PRAGMA thực tế khi startup, không âm thầm hạ mức bền vững nếu lỗi.
- Migration có version, thực hiện khi chưa nhận client. Không tự xóa DB khi schema cũ hoặc mở DB lỗi.

## 2. Mô hình quan hệ

```mermaid
erDiagram
    USERS ||--o{ ROOMS : owns
    USERS ||--o{ ROOM_MEMBERS : joins
    ROOMS ||--o{ ROOM_MEMBERS : contains
    ROOMS ||--o{ ROOM_QUESTIONS : snapshots
    USERS ||--o{ ATTEMPTS : takes
    ROOMS o|--o{ ATTEMPTS : creates
    ATTEMPTS ||--|{ ATTEMPT_QUESTIONS : snapshots
    ATTEMPT_QUESTIONS ||--o| ANSWERS : receives
```

Ngân hàng QUESTIONS là nguồn để tạo snapshot. Snapshot giữ `source_question_id` nhưng không phụ thuộc vào nội dung hiện tại của QUESTIONS; không xóa/sửa lịch sử khi sửa ngân hàng.

## 3. Từ điển dữ liệu

Tên cột dưới đây là baseline để viết migration M0/M1. `INTEGER` dùng signed 64-bit; ID phát ra giao thức nằm trong miền JSON an toàn. Timestamp là UTC millisecond. Các cột không ghi nullable mặc định NOT NULL.

### users

| Cột | Kiểu và ràng buộc |
| --- | --- |
| id | INTEGER PRIMARY KEY, dương |
| username | TEXT UNIQUE, 3-32 ký tự `[a-z0-9_]`, bất biến |
| password_algorithm | TEXT, v1 `pbkdf2_hmac_sha256` |
| password_iterations | INTEGER > 0, tham số gắn với từng tài khoản |
| password_salt | BLOB, 16 byte ngẫu nhiên |
| password_hash | BLOB, 32 byte |
| created_at_ms | INTEGER |

### questions

| Cột | Kiểu và ràng buộc |
| --- | --- |
| id | INTEGER PRIMARY KEY, dương; seed ID ổn định |
| text | TEXT UTF-8, không rỗng, tối đa 1024 byte |
| option_a / option_b / option_c / option_d | TEXT UTF-8, mỗi lựa chọn không rỗng và tối đa 256 byte |
| correct_choice | TEXT CHECK IN ('A','B','C','D'), chỉ ở server |
| active | INTEGER CHECK IN (0,1) |
| updated_at_ms | INTEGER |

Validation thêm: biểu diễn JSON công khai của một Question, kể cả escape, tối đa 4096 byte. Với tối đa 50 câu, tổng phần câu hỏi dưới khoảng 200 KiB; serializer vẫn kiểm tra toàn frame không vượt 262144 byte trước commit start. Nếu vượt thì rollback và trả INTERNAL_ERROR, ghi log lỗi cấu hình; không đưa một phần thí sinh vào RUNNING.

### rooms

| Cột | Kiểu và ràng buộc |
| --- | --- |
| id | INTEGER PRIMARY KEY |
| owner_id | INTEGER FK users.id |
| state | TEXT CHECK IN ('WAITING','RUNNING','FINISHED') |
| question_count | INTEGER, 1-50 |
| duration_sec | INTEGER, 30-7200 |
| capacity | INTEGER, v1 bằng 32 |
| created_at_ms | INTEGER |
| started_at_ms / ends_at_ms / finished_at_ms | INTEGER nullable khi chưa start/kết thúc |
| finish_reason | TEXT nullable, DEADLINE hoặc SERVER_RESTART |

Index: `(state, id)`, `(owner_id, state)`. WAITING phải có các thời điểm start/end/finish và finish_reason null; RUNNING có start/end và chưa có finish; FINISHED có đủ thời điểm và lý do.

### room_members

| Cột | Kiểu và ràng buộc |
| --- | --- |
| room_id | INTEGER FK rooms.id |
| user_id | INTEGER FK users.id |
| joined_at_ms | INTEGER |

PRIMARY KEY `(room_id, user_id)`; index `user_id`. LEAVE chỉ xóa dòng khi WAITING. Sau start, giữ danh sách làm lịch sử; không xóa khi logout. Chủ phòng không có dòng membership trong phòng mình.

### room_questions

| Cột | Kiểu và ràng buộc |
| --- | --- |
| room_id | INTEGER FK rooms.id |
| question_id | INTEGER, ID công khai của câu trong bộ đề này |
| ordinal | INTEGER từ 1 đến question_count |
| source_question_id | INTEGER, nguồn ngân hàng tại lúc start |
| text / option_a / option_b / option_c / option_d / correct_choice | Snapshot đầy đủ, cùng giới hạn questions |

PRIMARY KEY `(room_id, question_id)`; UNIQUE `(room_id, ordinal)`. Không thay đổi sau start. `question_id` v1 dùng ID nguồn đã chọn, không chọn trùng trong cùng đề.

### attempts

| Cột | Kiểu và ràng buộc |
| --- | --- |
| id | INTEGER PRIMARY KEY |
| user_id | INTEGER FK users.id |
| mode | TEXT CHECK IN ('PRACTICE','ROOM') |
| room_id | INTEGER nullable FK rooms.id; null đúng khi mode PRACTICE |
| status | TEXT CHECK IN ('ACTIVE','SUBMITTED','EXPIRED','ABORTED') |
| question_count | INTEGER, 1-50 |
| started_at_ms / ends_at_ms | INTEGER |
| finalized_at_ms | INTEGER nullable khi ACTIVE |
| correct_count | INTEGER nullable; SUBMITTED/EXPIRED trong 0..question_count; ACTIVE/ABORTED là null |
| abort_reason | TEXT nullable; ABORTED dùng SERVER_RESTART |

UNIQUE `(room_id, user_id)` đối với bài ROOM, bảo đảm một thí sinh chỉ có một bài trong phòng. Index `(user_id, id)` và `(room_id, status)`; partial unique index một PRACTICE ACTIVE cho mỗi user.

### attempt_questions

| Cột | Kiểu và ràng buộc |
| --- | --- |
| attempt_id | INTEGER FK attempts.id |
| question_id / ordinal / source_question_id | Như room_questions |
| text / option_a / option_b / option_c / option_d / correct_choice | Snapshot đầy đủ của bài |

PRIMARY KEY `(attempt_id, question_id)`; UNIQUE `(attempt_id, ordinal)`. Bài ROOM copy đúng snapshot room_questions; bài PRACTICE tạo snapshot độc lập. Sao chép này đơn giản hóa grading và khôi phục, đổi lại tăng dung lượng trong giới hạn lab.

### answers

| Cột | Kiểu và ràng buộc |
| --- | --- |
| attempt_id / question_id | Composite FK đến attempt_questions |
| choice | TEXT CHECK IN ('A','B','C','D') |
| saved_at_ms | INTEGER |

PRIMARY KEY `(attempt_id, question_id)`. Không có dòng nghĩa là chưa chọn; ANSWER_SET choice null xóa dòng. Không lưu một cột điểm do client gửi.

## 4. Bất biến ở tầng dịch vụ

Các điều kiện sau phải kiểm tra bên trong transaction, không chỉ kiểm tra giao diện:

1. Mỗi tài khoản tối đa một hoạt động chưa kết thúc: owned room WAITING/RUNNING, membership trong room WAITING/RUNNING hoặc practice ACTIVE.
2. JOIN và LEAVE chỉ áp dụng khi WAITING; số thí sinh không vượt capacity; chủ phòng không là thí sinh trong phòng đó.
3. ROOM_START chỉ từ WAITING, ít nhất một member; mọi attempt có cùng đề/start/end; không tạo hai lần.
4. ANSWER_SET/SUBMIT chỉ tác động bài của user hiện tại trước deadline.
5. Chỉ chuyển ACTIVE sang terminal một lần, trừ bước recovery chuyển bài của phòng bị gián đoạn sang ABORTED theo quy tắc riêng.
6. Không phát sinh kết quả công khai cho phòng RUNNING; dù DB đã có correct_count của người nộp sớm, serializer/API vẫn phải che đi.
7. Mỗi bài có đúng question_count snapshot, ordinal liên tục và không lộ correct_choice ra client.

SQLite CHECK/UNIQUE/FK giữ các ràng buộc cục bộ; điều kiện liên quan nhiều bảng do service kiểm tra và cập nhật nguyên tử.

## 5. Transaction quan trọng

| Thao tác | Trong một transaction | Sau commit |
| --- | --- | --- |
| REGISTER | Recheck username, insert salt/hash/params | ACK, log thành công |
| ROOM_CREATE/JOIN/LEAVE | Recheck hoạt động/trạng thái/capacity, thay đổi dữ liệu | ACK, cập nhật cache, event |
| ROOM_START | Recheck quyền/WAITING/ngân hàng; chọn đề; tạo room_questions, attempts và attempt_questions cho mọi member; cập nhật RUNNING và thời điểm chung | Thêm timer monotonic, ACK host, gửi đề từng thí sinh |
| PRACTICE_START | Recheck rảnh, chọn và snapshot đề, insert ACTIVE với deadline | Thêm timer, trả đề |
| ANSWER_SET | Recheck ACTIVE/quyền/deadline, upsert hoặc delete answer | ACK saved; không chấm/công bố |
| ATTEMPT_SUBMIT | Recheck quyền/deadline/status; thay full answers; tính điểm từ snapshot; chuyển SUBMITTED | Receipt, chỉ kèm điểm khi được công bố |
| Hết giờ luyện tập | Chấm answers đã lưu; chuyển EXPIRED | Receipt và result event |
| Hết giờ phòng | Chấm các bài ACTIVE sang EXPIRED, giữ SUBMITTED, đặt FINISHED/DEADLINE | Event công bố cho toàn bộ phòng |
| Recovery startup | Các thay đổi ở mục 8 | Nạp lại state chờ/lịch sử, bắt đầu listen |

Cache RAM chỉ cập nhật sau commit; rollback không được để room/attempt ở trạng thái mới trong RAM. Khi lỗi transaction, giữ state cũ và báo lỗi; với finalize deadline phải lên lịch retry có giới hạn, không công bố điểm chưa commit. Trong thời gian retry, handler vẫn từ chối mọi đáp án muộn dựa trên deadline.

Nếu server commit xong nhưng mất kết nối trước ACK, dữ liệu vẫn có hiệu lực. Client truy vấn trạng thái rồi retry command theo ngữ nghĩa từng op. Chỉ ATTEMPT_SUBMIT có bảo đảm receipt lặp lại ở cấp nghiệp vụ; không dùng request ID như khóa idempotency lưu toàn hệ thống.

## 6. Ngân hàng câu hỏi

File seed chỉ ở server, dạng:

```json
{
  "schema_version": 1,
  "questions": [
    {
      "id": 1,
      "text": "TCP là giao thức hướng dòng hay hướng thông điệp?",
      "options": {
        "A": "Hướng dòng byte",
        "B": "Hướng thông điệp",
        "C": "Chỉ truyền được văn bản",
        "D": "Không cần kết nối"
      },
      "correct_choice": "A",
      "active": true
    }
  ]
}
```

- Đây chỉ là minh họa schema; fixture chính thức cần ít nhất 50 câu để demo cấu hình phòng tối đa và 10 câu cho luyện tập mặc định.
- Import validate toàn bộ file trước transaction; ID trùng, thiếu lựa chọn, sai đáp án, sai UTF-8/kích thước thì từ chối cả batch, báo vị trí lỗi.
- Seed lần đầu bằng thao tác explicit; không upsert đè câu hỏi lịch sử mỗi startup. Sửa ngân hàng không sửa snapshot.
- Chọn không hoàn lại bằng nguồn ngẫu nhiên phía server; test có thể inject bộ chọn xác định. Không nhận seed hoặc correct_choice từ client.

## 7. Mật khẩu, session và log

### Mật khẩu

- Dùng OpenSSL libcrypto: PBKDF2-HMAC-SHA256, salt 16 byte lấy từ nguồn ngẫu nhiên crypto, derived key 32 byte.
- Tham số khởi điểm của dự án: 600000 iterations. Đây là quyết định v1 cần benchmark ở M1, không phải con số trích từ lecture notes. Lưu số iterations theo tài khoản để có thể điều chỉnh sau này.
- So sánh hash bằng hàm constant-time từ thư viện. Không dùng MD5/SHA đơn lẻ hoặc hash tự viết.
- Tính toán trong worker; kiểm tra lỗi RNG/hash, không tạo tài khoản nếu thất bại. Lỗi đăng nhập không phân biệt tài khoản không tồn tại; có thể verify với dummy record để giảm khác biệt đường xử lý.
- Không ghi mật khẩu/hash/salt vào log, không gửi lại chúng trong response. File DB có quyền truy cập chỉ cho tài khoản chạy server theo môi trường demo.

Main thread lưu `user_id` trên kết nối đã đăng nhập và tra phiên theo `user_id` trong tối đa 128 kết nối. Gán sau khi verify thành công và kiểm tra tài khoản còn trống phiên. Logout xóa `user_id`; đóng kết nối giải phóng cả phiên. Khi nhận kết quả worker, server kiểm tra cả `connection_id` và `request_id` của job trước khi ghi tài khoản hoặc gán phiên.

### Log

JSON Lines, UTF-8, mỗi dòng là một object được serialize bằng thư viện để không bị chèn newline giả. Tên dự kiến `logs/server.jsonl`, cấu hình được.

```json
{"time_ms":1794618000000,"level":"INFO","event":"ATTEMPT_SUBMITTED","connection_id":18,"request_id":9,"user_id":4,"room_id":12,"attempt_id":41,"outcome":"SUCCESS"}
```

Trường bắt buộc: time_ms, level, event, outcome. Trường theo ngữ cảnh: connection_id, request_id, user_id, room_id, attempt_id, peer, error_code, duration_ms. Không dump toàn request hoặc đáp án người dùng.

Sự kiện cần log: SERVER_STARTED/STOPPED, CONNECT/DISCONNECT, REGISTER/LOGIN/LOGOUT (thành công và thất bại), PERMISSION_DENIED, ROOM_CREATED/JOINED/LEFT/STARTED/FINISHED, PRACTICE_STARTED, ATTEMPT_SUBMITTED/EXPIRED/ABORTED, PROTOCOL_ERROR, SLOW_CONSUMER, STORAGE_ERROR, AUTH_QUEUE_FULL. ANSWER_SET có thể chỉ log metadata hoặc đếm, không ghi nội dung.

Startup không mở được log thì dừng với thông báo rõ. Log ghi lỗi trong lúc đang thi: báo stderr, đánh dấu `log_degraded`, thử mở lại có backoff; không làm chết server hoặc sửa điểm. Phải ghi nhận hạn chế log trong báo cáo nếu không khắc phục được. Log phục vụ theo dõi, DB mới là nguồn kết quả.

## 8. Khởi động lại và mất kết nối

Recovery chạy trước khi nhận client, trong một transaction:

1. Với mọi room RUNNING của lần chạy trước: chuyển toàn bộ attempt của room đó, kể cả SUBMITTED chưa công bố, sang ABORTED; xóa giá trị correct_count, ghi abort_reason SERVER_RESTART và finalized_at_ms thời điểm recovery.
2. Đặt các room trên FINISHED, finish_reason SERVER_RESTART, finished_at_ms thời điểm recovery. Giữ start/end cũ để lịch sử thể hiện lịch thi ban đầu.
3. Chuyển practice ACTIVE sang ABORTED. Practice SUBMITTED/EXPIRED và room FINISHED từ trước không đổi.
4. Giữ phòng WAITING và membership. Session cũ không khôi phục; mọi người phải login lại.
5. Commit, ghi log ABORTED/RECOVERY rồi mới bắt đầu listen. Nếu recovery lỗi, dừng startup thay vì phục vụ với trạng thái nửa cập nhật.

Mất kết nối khi tiến trình server vẫn chạy không thực hiện recovery: timer/answers/attempt còn nguyên. Không lưu event để replay, client lấy state hiện tại qua API. Kết quả đã commit tồn tại dù thông báo tới người thi thất bại.
