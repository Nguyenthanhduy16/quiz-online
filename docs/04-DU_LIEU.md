# Đặc tả dữ liệu và tính bền vững v3

## 1. Nguyên tắc

- Mọi dữ liệu nằm trong các mảng struct của `server_t` (RAM). Ba file text trong thư mục `--data` (mặc định `runtime/`) là bản lưu bền vững: `users.txt`, `attempts.txt`, `rooms.txt`. Không dùng thư viện cơ sở dữ liệu.
- Server đọc cả ba file một lần lúc khởi động. Sau mỗi thay đổi (đăng ký, tạo bài, lưu đáp án, chốt bài, tạo/vào/rời phòng), `save_data()` ghi lại **toàn bộ** ba file.
- Mỗi file được ghi ra `<tên>.tmp` rồi `rename()` đè lên file cũ. `rename` trong cùng thư mục là nguyên tử, nên nếu server chết giữa lúc ghi thì file cũ vẫn nguyên.
- Server chạy một luồng nên không có hai lệnh cùng sửa dữ liệu; không cần khóa hay transaction.
- Kết nối, phiên đăng nhập và deadline monotonic chỉ có trong RAM. Không dùng fd làm khóa tài khoản hoặc bài thi.
- Chỉ server đọc các file này và file câu hỏi; client không truy cập trực tiếp. Thư mục dữ liệu tạo với quyền 0700, file 0600 (`umask(0077)`).

## 2. ID

ID của user, bài làm và phòng bằng **vị trí trong mảng + 1**. Không bao giờ xóa bản ghi (bài và phòng cũ là lịch sử), nên tra cứu theo ID là truy cập mảng trực tiếp: `server->attempts[id - 1]`. Khi đọc file, dòng thứ *n* phải có ID *n*; sai thì server từ chối khởi động.

Giới hạn mảng: `MAX_USERS` 1000, `MAX_ATTEMPTS` 5000, `MAX_ROOMS` 500. Đầy thì lệnh tạo mới trả `503 BUSY LIMIT_EXCEEDED`.

## 3. Định dạng file

Mỗi bản ghi một dòng, các trường cách nhau một dấu cách. Không trường nào chứa dấu cách (username chỉ gồm `[a-z0-9_]`, trạng thái là từ viết hoa).

### users.txt

```text
<id> <username> <salt hex 32 ký tự> <hash hex 64 ký tự>
1 alice ebb3869288b98dc9842d9c25090ad26c 78c2fcfa…
```

Salt 16 byte và hash PBKDF2 32 byte ghi dạng hex. Số vòng lặp là hằng `PASSWORD_ITERATIONS` (10000), không lưu theo tài khoản.

### attempts.txt

```text
<id> <user_id> <room_id> <status> <correct> <id câu 1,id câu 2,...> <đáp án>
1 1 0 SUBMITTED 6 50,10,8,14,55,51,33,18,48,53 AAB-AAAACA
2 1 0 ACTIVE -1 3,9,12,41,7,22,30,5,17,60 ----------
```

| Trường | Ý nghĩa |
| --- | --- |
| room_id | 0 với bài luyện tập, ngược lại là ID phòng |
| status | `ACTIVE`, `SUBMITTED`, `EXPIRED` hoặc `ABORTED` |
| correct | Số câu đúng; `-1` khi chưa chấm (ACTIVE, ABORTED) |
| id câu | Thứ tự câu của bài, 1–50 ID cách nhau bởi dấu phẩy |
| đáp án | Mỗi câu một ký tự `A`–`D`, `-` là chưa chọn. Độ dài bằng số câu |

Bài chỉ lưu ID câu hỏi, không chép nội dung. Khi hiển thị và chấm, server tra nội dung và đáp án đúng trong ngân hàng đã nạp. Nếu một ID không còn trong file câu hỏi ở lần chạy sau, dòng `Q` hiện `(deleted)` và câu đó tính sai.

Deadline (`deadline_ms` của bài và của phòng) chỉ nằm trong RAM vì đồng hồ monotonic không còn ý nghĩa sau khi server khởi động lại.

### rooms.txt

```text
<id> <owner_id> <state> <số câu> <số giây> <thành viên 1,thành viên 2,...|->
1 1 WAITING 10 60 2,3
2 4 FINISHED 5 30 -
```

`state` là `WAITING`, `RUNNING` hoặc `FINISHED`. Danh sách thành viên rỗng ghi `-`. Chủ phòng không nằm trong danh sách thành viên. Sức chứa cố định `ROOM_CAPACITY` 32.

## 4. Bất biến ở tầng xử lý lệnh

1. Mỗi tài khoản tối đa một hoạt động chưa kết thúc: chủ phòng chưa FINISHED, thành viên phòng chưa FINISHED hoặc có bài ACTIVE (`user_busy` trong `commands.c`).
2. JOIN và LEAVE chỉ áp dụng khi WAITING; số thí sinh không vượt 32; JOIN lặp không tăng số người.
3. ROOM_START chỉ từ WAITING, ít nhất một thành viên, đủ câu hỏi (M4: mọi bài có cùng đề và hạn giờ).
4. ANSWER/SUBMIT chỉ tác động bài của user hiện tại, trước deadline.
5. Chỉ chuyển ACTIVE sang trạng thái cuối một lần (`finalize_attempt`), trừ bước khôi phục chuyển ACTIVE sang ABORTED.
6. Không công bố điểm bài phòng khi phòng chưa FINISHED (`PENDING`).
7. Không gửi đáp án đúng cho client.

## 5. Lưu và lỗi ghi file

| Thao tác | Thay đổi trong RAM | Sau đó |
| --- | --- | --- |
| REGISTER | Thêm user với salt/hash mới | `save_data`, ACK |
| PRACTICE | Thêm bài ACTIVE, chọn 10 câu, đặt deadline | `save_data`, gửi đề |
| ANSWER | Sửa một ký tự trong `answers` | `save_data`, `200 OK SAVED` |
| SUBMIT / hết giờ | Chấm từ `answers`, đặt `correct` và status | `save_data`, FINAL hoặc EVENT RESULT |
| ROOM_CREATE/JOIN/LEAVE | Thêm phòng, sửa danh sách thành viên | `save_data`, ACK, EVENT ROOM_UPDATED |
| ROOM_START | Thêm một bài ACTIVE cho mỗi thí sinh (cùng đề, cùng deadline), phòng RUNNING, đặt deadline phòng | `save_data` một lần, STARTED, EVENT EXAM_STARTED |
| Hết giờ phòng | Chấm các bài ACTIVE của phòng thành EXPIRED, phòng FINISHED | `save_data` một lần, EVENT RESULT, EVENT ROOM_FINISHED |

Nếu ghi file lỗi (đĩa đầy, mất quyền ghi), server ghi log `WARN STORAGE_ERROR` và **vẫn phục vụ** với dữ liệu trong RAM. Vì mỗi lần lưu viết lại toàn bộ file, lần lưu thành công kế tiếp sẽ ghi bù mọi thay đổi trước đó. Nếu server dừng trước lần lưu thành công đó, các thay đổi kể từ lần lưu cuối bị mất.

## 6. Ngân hàng câu hỏi

Server đọc file câu hỏi lúc khởi động (`--questions`, mặc định `data/questions.sample.txt`). File văn bản UTF-8, mỗi câu một dòng gồm 7 trường cách nhau bởi `|`:

```text
# id|nội dung|A|B|C|D|đáp án đúng
1|TCP là giao thức hướng dòng hay hướng thông điệp?|Hướng dòng byte|Hướng thông điệp|Chỉ truyền được văn bản|Không cần kết nối|A
```

| Trường | Quy tắc (`src/server/questions.c`) |
| --- | --- |
| Cả dòng | Đúng 7 trường. Dòng trống, chỉ có dấu cách/tab hoặc bắt đầu bằng `#` được bỏ qua. Bỏ `\r\n` cuối dòng |
| id | Chỉ gồm chữ số, từ 1 đến 2147483647, không trùng trong file |
| nội dung, A–D | Bỏ dấu cách/tab ở hai đầu; không rỗng, tối đa 1024 byte (nội dung) hoặc 256 byte (lựa chọn). Nội dung được chép nguyên văn, không kiểm tra UTF-8 |
| đáp án đúng | Đúng một chữ `A`, `B`, `C` hoặc `D` |

File có lỗi hoặc không có câu nào thì server báo `Load questions <file>: line <n>: <lý do>` và không khởi động. Muốn đổi ngân hàng câu hỏi thì sửa file rồi khởi động lại server.

Chọn đề: `pick_questions` lấy ngẫu nhiên bằng `rand()` và bỏ ID đã chọn, nên các câu không trùng. Người gọi kiểm tra trước ngân hàng có đủ câu; thiếu thì trả `409 CONFLICT QUESTION_BANK_INSUFFICIENT`.

## 7. Mật khẩu, session và log

### Mật khẩu

- Dùng OpenSSL libcrypto: PBKDF2-HMAC-SHA256, salt 16 byte lấy từ `RAND_bytes`, kết quả 32 byte, 10000 vòng.
- So sánh hash bằng `CRYPTO_memcmp`. Lỗi RNG/hash thì không tạo tài khoản.
- Không ghi mật khẩu/hash/salt vào log, không gửi lại chúng trong response.

Phiên đăng nhập là trường `user_id` trong `client_t` của kết nối. LOGIN kiểm tra không có kết nối nào khác (chưa đóng) đang giữ cùng `user_id` rồi mới gán; LOGOUT đặt lại 0; đóng kết nối giải phóng phiên.

### Log

File văn bản UTF-8, mặc định `<data>/server.log`, cấu hình bằng `--log`. Mỗi sự kiện một dòng:

```text
<time_ms> <LEVEL> <EVENT> key=value ...
1794618000000 INFO LOGIN conn=18 user=4 username=alice result=OK
1794618000500 WARN LOGIN conn=19 result=INVALID_CREDENTIALS
```

- `LEVEL` là INFO khi thành công, WARN khi lỗi.
- Giá trị chỉ là số, mã lý do hoặc username đã qua kiểm tra `[a-z0-9_]`. Không ghi nguyên dòng lệnh người dùng gửi.
- Sự kiện: SERVER_STARTED/STOPPED, CONNECT/DISCONNECT, REGISTER/LOGIN/LOGOUT, PERMISSION_DENIED, ROOM_CREATED/JOINED/LEFT, ROOM_STARTED/FINISHED, PRACTICE_STARTED, ATTEMPT_SUBMITTED/EXPIRED/ABORTED, BAD_LINE, SLOW_CLIENT, STORAGE_ERROR.
- Không mở được log lúc khởi động thì dừng. Ghi log lỗi trong lúc chạy thì báo stderr và tiếp tục phục vụ.

## 8. Khởi động lại và mất kết nối

`storage_load` chạy trước khi nhận client:

1. Đọc `users.txt`, `attempts.txt`, `rooms.txt`. File chưa có (lần chạy đầu) coi như rỗng. File sai định dạng thì dừng khởi động.
2. Mọi bài ACTIVE của lần chạy trước chuyển sang ABORTED vì deadline đã mất; ghi lại file và log `ATTEMPT_ABORTED count=<n> reason=SERVER_RESTART`.
3. Giữ phòng WAITING và danh sách thành viên. Session cũ không khôi phục; mọi người phải đăng nhập lại.
4. Phòng RUNNING của lần chạy trước chuyển FINISHED và mọi bài của phòng đó chuyển ABORTED, kể cả bài đã SUBMITTED nhưng chưa công bố. Phòng FINISHED từ trước không đổi.

Mất kết nối khi server vẫn chạy không làm mất gì: bài vẫn tính giờ và được chấm khi hết hạn. Không lưu event để gửi lại; client lấy trạng thái hiện tại bằng ATTEMPT_LIST/ATTEMPT_GET/RESULT.
