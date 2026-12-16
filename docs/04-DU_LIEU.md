# Đặc tả dữ liệu và tính bền vững v2

## 1. Nguyên tắc

- SQLite là nguồn dữ liệu bền vững; session/kết nối/deadline monotonic nằm trong RAM. Không dùng fd làm khóa tài khoản hoặc bài thi.
- Bật foreign keys trên connection; dùng prepared statement và bind tham số, không ghép SQL từ input.
- DB chỉ do server truy cập; client không đọc trực tiếp DB hoặc file ngân hàng câu hỏi.
- Commit trước khi ACK thành công/phát event. ACK đáp án chỉ có nghĩa bền vững sau khi transaction thành công.
- Cấu hình SQLite: `journal_mode=WAL`, `foreign_keys=ON`, `busy_timeout` 1000 ms.
- Khi khởi động, `db.c` chạy `CREATE TABLE IF NOT EXISTS` cho mọi bảng trước khi nhận client. Không tự xóa DB khi mở lỗi.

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

Tên cột dưới đây là baseline của schema trong `db.c`. `INTEGER` dùng signed 64-bit. Timestamp là UTC millisecond. Các cột không ghi nullable mặc định NOT NULL.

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

Validation thêm: nội dung và lựa chọn không chứa `|`, `\r`, `\n` vì dòng `Q` của giao thức dùng các ký tự này làm phân cách. Với giới hạn trên, một dòng `Q` luôn dưới 4096 byte; 50 câu dưới 110 KiB, vừa bộ đệm gửi 256 KiB.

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

PRIMARY KEY `(attempt_id, question_id)`. Không có dòng nghĩa là chưa chọn; `ANSWER ... -` xóa dòng. Không lưu một cột điểm do client gửi.

## 4. Bất biến ở tầng dịch vụ

Các điều kiện sau phải kiểm tra bên trong transaction, không chỉ kiểm tra giao diện:

1. Mỗi tài khoản tối đa một hoạt động chưa kết thúc: owned room WAITING/RUNNING, membership trong room WAITING/RUNNING hoặc practice ACTIVE.
2. JOIN và LEAVE chỉ áp dụng khi WAITING; số thí sinh không vượt capacity; chủ phòng không là thí sinh trong phòng đó.
3. ROOM_START chỉ từ WAITING, ít nhất một member; mọi attempt có cùng đề/start/end; không tạo hai lần.
4. ANSWER/SUBMIT chỉ tác động bài của user hiện tại trước deadline.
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
| ANSWER | Recheck ACTIVE/quyền/deadline, upsert hoặc delete answer | `200 OK SAVED`; không chấm/công bố |
| SUBMIT | Recheck quyền/deadline/status; tính điểm từ answers đã lưu và snapshot; chuyển SUBMITTED | Dòng FINAL, chỉ kèm điểm khi được công bố |
| Hết giờ luyện tập | Chấm answers đã lưu; chuyển EXPIRED | Receipt và result event |
| Hết giờ phòng | Chấm các bài ACTIVE sang EXPIRED, giữ SUBMITTED, đặt FINISHED/DEADLINE | Event công bố cho toàn bộ phòng |
| Recovery startup | Các thay đổi ở mục 8 | Nạp lại state chờ/lịch sử, bắt đầu listen |

Cache RAM chỉ cập nhật sau commit; rollback không được để room/attempt ở trạng thái mới trong RAM. Khi lỗi transaction, giữ state cũ và báo lỗi; với finalize deadline phải lên lịch retry có giới hạn, không công bố điểm chưa commit. Trong thời gian retry, handler vẫn từ chối mọi đáp án muộn dựa trên deadline.

Nếu server commit xong nhưng mất kết nối trước ACK, dữ liệu vẫn có hiệu lực. Client truy vấn trạng thái rồi retry command theo ngữ nghĩa từng op. Chỉ SUBMIT có bảo đảm trả lại cùng kết quả khi gửi lặp.

## 6. Ngân hàng câu hỏi

File seed chỉ ở server, dạng văn bản UTF-8, mỗi câu một dòng gồm 7 trường cách nhau bởi `|`:

```text
# id|nội dung|A|B|C|D|đáp án đúng
1|TCP là giao thức hướng dòng hay hướng thông điệp?|Hướng dòng byte|Hướng thông điệp|Chỉ truyền được văn bản|Không cần kết nối|A
```

Dòng trống và dòng bắt đầu bằng `#` được bỏ qua. Tên file mẫu: `data/questions.sample.txt`.

- Đây chỉ là minh họa định dạng; fixture chính thức cần ít nhất 50 câu để demo cấu hình phòng tối đa và 10 câu cho luyện tập mặc định.
- Import validate toàn bộ file trước transaction; ID trùng, thiếu trường, sai đáp án, sai UTF-8/kích thước thì từ chối cả batch, báo vị trí lỗi.
- Seed lần đầu bằng thao tác explicit; không upsert đè câu hỏi lịch sử mỗi startup. Sửa ngân hàng không sửa snapshot.
- Chọn không hoàn lại bằng nguồn ngẫu nhiên phía server; test có thể inject bộ chọn xác định. Không nhận seed hoặc correct_choice từ client.

Quy tắc kiểm tra chi tiết (cài trong `src/server/questions.c`):

| Trường | Quy tắc |
| --- | --- |
| Cả dòng | Đúng 7 trường. Bỏ `\r` cuối dòng (file CRLF) và BOM UTF-8 ở đầu file. Dòng chỉ có dấu cách/tab cũng coi là dòng trống |
| id | Chỉ gồm chữ số, từ 1 đến 2147483647, không trùng trong file và không trùng câu đã có trong DB |
| nội dung, A-D | Bỏ dấu cách/tab ở hai đầu; sau đó không rỗng, tối đa 1024 byte (nội dung) hoặc 256 byte (lựa chọn), UTF-8 hợp lệ và không chứa ký tự điều khiển (0x00-0x1F, 0x7F) |
| đáp án đúng | Đúng một chữ in hoa `A`, `B`, `C` hoặc `D` |

Một file có tối đa 5000 câu. File không có câu nào bị từ chối. Lỗi được báo dạng `line <n>: <lý do>`; lỗi trùng ID với DB báo ID bị trùng. Import chạy trong một transaction `BEGIN IMMEDIATE`: lỗi ở bất kỳ câu nào thì không câu nào được ghi.

Chọn đề: server đọc danh sách ID câu `active = 1`, xáo trộn Fisher-Yates một phần lấy `n` ID đầu, dùng `RAND_bytes` làm nguồn ngẫu nhiên (test truyền hàm sinh số cố định). Snapshot sao chép nội dung từ `questions` vào `attempt_questions` với `question_id = source_question_id = id nguồn` và `ordinal` từ 1; bước này chạy trong transaction của lệnh tạo bài.

## 7. Mật khẩu, session và log

### Mật khẩu

- Dùng OpenSSL libcrypto: PBKDF2-HMAC-SHA256, salt 16 byte lấy từ `RAND_bytes`, kết quả 32 byte.
- 10000 vòng, chạy ngay trong luồng chính (vài mili giây mỗi lần). Lưu số vòng theo tài khoản để có thể tăng sau này.
- So sánh hash bằng `CRYPTO_memcmp`. Lỗi RNG/hash thì không tạo tài khoản.
- Không ghi mật khẩu/hash/salt vào log, không gửi lại chúng trong response.

Phiên đăng nhập là trường `user_id` trong `client_t` của kết nối. LOGIN kiểm tra không có client nào khác đang giữ cùng `user_id` rồi mới gán; LOGOUT đặt lại 0; đóng kết nối giải phóng phiên.

### Log

File văn bản UTF-8, mặc định `runtime/server.log`, cấu hình bằng `--log`. Mỗi sự kiện một dòng:

```text
<time_ms> <LEVEL> <EVENT> key=value ...
1794618000000 INFO LOGIN conn=18 peer=127.0.0.1:50122 user=4 result=OK
1794618000500 WARN LOGIN conn=19 peer=127.0.0.1:50130 result=INVALID_CREDENTIALS
```

- `LEVEL` là INFO khi thành công, WARN khi lỗi.
- Giá trị chỉ là số, mã lý do hoặc username đã qua kiểm tra `[a-z0-9_]`, nên không có dấu cách hay xuống dòng lạ chèn vào log. Không ghi nguyên dòng lệnh người dùng gửi.
- Sự kiện cần log: SERVER_STARTED/STOPPED, CONNECT/DISCONNECT, REGISTER/LOGIN/LOGOUT (thành công và thất bại), PERMISSION_DENIED, ROOM_CREATED/JOINED/LEFT/STARTED/FINISHED, PRACTICE_STARTED, ATTEMPT_SUBMITTED/EXPIRED/ABORTED, BAD_LINE, SLOW_CLIENT, STORAGE_ERROR.
- Không mở được log lúc khởi động thì dừng. Ghi log lỗi trong lúc chạy thì báo stderr và tiếp tục phục vụ; DB mới là nguồn kết quả.

## 8. Khởi động lại và mất kết nối

Recovery chạy trước khi nhận client, trong một transaction:

1. Với mọi room RUNNING của lần chạy trước: chuyển toàn bộ attempt của room đó, kể cả SUBMITTED chưa công bố, sang ABORTED; xóa giá trị correct_count, ghi abort_reason SERVER_RESTART và finalized_at_ms thời điểm recovery.
2. Đặt các room trên FINISHED, finish_reason SERVER_RESTART, finished_at_ms thời điểm recovery. Giữ start/end cũ để lịch sử thể hiện lịch thi ban đầu.
3. Chuyển practice ACTIVE sang ABORTED. Practice SUBMITTED/EXPIRED và room FINISHED từ trước không đổi.
4. Giữ phòng WAITING và membership. Session cũ không khôi phục; mọi người phải login lại.
5. Commit, ghi log ABORTED/RECOVERY rồi mới bắt đầu listen. Nếu recovery lỗi, dừng startup thay vì phục vụ với trạng thái nửa cập nhật.

Mất kết nối khi tiến trình server vẫn chạy không thực hiện recovery: timer/answers/attempt còn nguyên. Không lưu event để replay, client lấy state hiện tại qua API. Kết quả đã commit tồn tại dù thông báo tới người thi thất bại.
