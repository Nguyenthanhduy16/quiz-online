# Đặc tả giao thức Quiz Protocol v3 (text theo dòng)

## 1. Transport và định dạng dòng

- TCP, IPv4, port mặc định 5500, cấu hình được bằng tham số.
- Mỗi thông điệp là **một dòng văn bản UTF-8 kết thúc bằng `\n`**. Bên nhận chấp nhận cả `\r\n` và bỏ `\r` ở cuối dòng.
- Một lần `recv()` có thể chứa một phần dòng hoặc nhiều dòng. Bên nhận gom byte vào bộ đệm riêng của từng kết nối, chỉ xử lý khi đã gặp `\n`, phần còn dư giữ lại cho lần sau.
- Các phần trong dòng cách nhau bởi một hoặc nhiều dấu cách/tab. Riêng dòng câu hỏi `Q` dùng thêm `|` để tách nội dung vì nội dung có dấu cách (mục 5).
- Tên lệnh viết HOA trong tài liệu nhưng server **không phân biệt hoa thường** (`login`, `Login`, `LOGIN` như nhau). Tham số giữ nguyên. Client CLI gửi nguyên văn những gì người dùng gõ.
- Dòng rỗng (chỉ có dấu cách) bị bỏ qua, không có response.

Giới hạn:

| Hướng | Độ dài tối đa một dòng (kể cả `\n`) | Vượt giới hạn |
| --- | --- | --- |
| Client → server | 512 byte | Server trả `400 BAD_REQUEST LINE_TOO_LONG` rồi đóng kết nối |
| Server → client | 4096 byte | Không xảy ra vì nội dung câu hỏi bị giới hạn khi nạp |

Ví dụ trên đường truyền, client gõ `login alice 12345678`:

```text
C → S:  login alice 12345678\n
S → C:  200 OK LOGGED_IN 1 alice\n
```

## 2. Response và event

Mỗi lệnh nhận đúng một **response**. Dòng đầu có dạng:

```text
<CODE> <STATUS> [nội dung]
```

| Code | Status | Ý nghĩa |
| --- | --- | --- |
| 200 | OK | Thành công |
| 400 | BAD_REQUEST | Sai cú pháp, sai số tham số hoặc giá trị ngoài miền |
| 401 | UNAUTHORIZED | Chưa đăng nhập hoặc sai tài khoản/mật khẩu |
| 403 | FORBIDDEN | Đã đăng nhập nhưng không có quyền trên tài nguyên |
| 404 | NOT_FOUND | Không có phòng/bài tương ứng |
| 409 | CONFLICT | Trạng thái hiện tại không cho phép thao tác |
| 500 | SERVER_ERROR | Lỗi lưu trữ hoặc lỗi nội bộ |
| 503 | BUSY | Quá giới hạn tài nguyên của server |

- Response lỗi luôn có **một mã lý do** viết HOA ngay sau status, ví dụ `409 CONFLICT USERNAME_TAKEN`. Client xử lý theo code và mã lý do, không phân tích câu chữ.
- Response thành công có thể kèm **khối dữ liệu**: tham số cuối cùng của dòng đầu là số dòng N, ngay sau đó là đúng N dòng dữ liệu. Các dòng đầu có khối là `200 OK HELP`, `200 OK ROOMS`, `200 OK ATTEMPTS`, `200 OK RESULTS`, `200 OK ATTEMPT` và `EVENT EXAM_STARTED`.
- Server ghi toàn bộ một response (dòng đầu + khối dữ liệu) vào bộ đệm gửi trong một lần xử lý, nên không có dòng nào khác chen vào giữa.
- Server xử lý các lệnh của một kết nối theo đúng thứ tự nhận, nên client có thể gửi nhiều lệnh liền nhau và nhận response theo đúng thứ tự đó.

**Event** là dòng do server chủ động gửi, luôn bắt đầu bằng `EVENT`:

```text
EVENT <TÊN_EVENT> [tham số...]
```

Event có thể đến bất cứ lúc nào giữa hai response, kể cả khi người dùng đang gõ lệnh. Event có khối dữ liệu dùng cùng quy tắc "N dòng theo sau".

## 3. Danh sách lệnh

Cột "Khi nào được dùng" tóm tắt điều kiện; quy tắc nghiệp vụ đầy đủ ở [đặc tả yêu cầu](01-YEU_CAU.md).

| Lệnh | Response thành công | Khi nào được dùng |
| --- | --- | --- |
| `PING` | `200 OK PONG` | Mọi lúc |
| `QUIT` | `200 OK BYE` rồi server đóng kết nối | Mọi lúc; không rời phòng/hủy bài |
| `HELP` | `200 OK HELP <N>` + N dòng mô tả lệnh | Mọi lúc |
| `REGISTER <username> <password>` | `200 OK REGISTERED <user_id>` | Chưa đăng nhập; đăng ký không tự đăng nhập |
| `LOGIN <username> <password>` | `200 OK LOGGED_IN <user_id> <username>` | Chưa đăng nhập |
| `LOGOUT` | `200 OK LOGGED_OUT` | Đã đăng nhập; không hủy bài/phòng |
| `PRACTICE` | Khối bài làm (mục 5), header `200 OK ATTEMPT ...` | Đã đăng nhập, đang rảnh |
| `ROOM_CREATE <question_count> <duration_sec>` | `200 OK ROOM <room_id>` | Đã đăng nhập, đang rảnh |
| `ROOM_LIST` | `200 OK ROOMS <N>` + N dòng `ROOM` | Đã đăng nhập |
| `ROOM_JOIN <room_id>` | `200 OK JOINED <room_id> <member_count>` | Phòng WAITING, còn chỗ, đang rảnh |
| `ROOM_LEAVE <room_id>` | `200 OK LEFT <room_id>` | Thí sinh của phòng WAITING |
| `ROOM_START <room_id>` | `200 OK STARTED <room_id> <duration_sec>` | Chủ phòng, phòng WAITING có thí sinh |
| `ANSWER <attempt_id> <question_id> <A\|B\|C\|D\|->` | `200 OK SAVED <attempt_id> <question_id> <choice>` | Bài của mình còn ACTIVE, trước deadline; `-` xóa đáp án |
| `SUBMIT <attempt_id>` | `200 OK FINAL <attempt_id> <status> <score>` | Bài của mình (mục 6) |
| `ATTEMPT_LIST` | `200 OK ATTEMPTS <N>` + N dòng `ATTEMPT` | Đã đăng nhập; chỉ bài của mình |
| `ATTEMPT_GET <attempt_id>` | Khối bài làm (mục 5) | Chủ bài; dùng để lấy lại đề sau khi đăng nhập lại |
| `RESULT <attempt_id>` | `200 OK RESULT <attempt_id> <status> <correct>/<total>` | Chủ bài; luyện tập đã kết thúc hoặc phòng FINISHED |
| `ROOM_RESULTS <room_id>` | `200 OK RESULTS <room_id> <N>` + N dòng `R` | Chủ phòng, phòng FINISHED |

Quy tắc tham số:

- `username`: 3-32 ký tự `[a-z0-9_]`.
- `password`: 8-64 ký tự ASCII nhìn thấy được (mã 33-126), không có dấu cách. Mật khẩu đi trên TCP thuần, chỉ dùng trong môi trường lab.
- Số nguyên (ID, số câu, giây) viết thập phân, không dấu, không có số 0 ở đầu; ngoài miền thì trả `400 BAD_REQUEST INVALID_ARGUMENT`.
- Thừa hoặc thiếu tham số trả `400 BAD_REQUEST INVALID_ARGUMENT`. Lệnh không tồn tại trả `400 BAD_REQUEST UNKNOWN_COMMAND`.

Khách gọi lệnh phòng nhận `401 UNAUTHORIZED AUTH_REQUIRED`.

- Tạo phòng với 1–50 câu và 30–7200 giây, ngân hàng phải có đủ số câu. Mỗi phòng tối đa 32 thí sinh; server lưu tối đa 500 phòng. Dùng `503 BUSY LIMIT_EXCEEDED` khi hết chỗ lưu phòng và `409 CONFLICT ROOM_FULL` khi phòng đủ người.
- Mỗi tài khoản chỉ được tổ chức, tham gia một phòng chưa kết thúc hoặc làm một bài luyện tập. Vi phạm trả `409 CONFLICT ACTIVITY_CONFLICT`, kể cả chủ phòng tự JOIN. JOIN lại cùng phòng WAITING trả JOINED với số thành viên hiện tại, không phát thêm event.
- Sau JOIN hoặc LEAVE thành công, server gửi phản hồi cho người thao tác trước, rồi gửi ROOM_UPDATED cho chủ phòng và các thành viên hiện có đang online. Người vừa rời chỉ nhận LEFT. LEAVE khi chưa tham gia trả `403 FORBIDDEN NOT_MEMBER`.
- `ROOM_START` kiểm tra theo thứ tự: phòng tồn tại (`404 NOT_FOUND ROOM_NOT_FOUND`), người gọi là chủ phòng (`403 FORBIDDEN NOT_OWNER`), phòng WAITING (`409 CONFLICT ROOM_NOT_WAITING`), có thí sinh (`409 CONFLICT ROOM_EMPTY`), đủ câu hỏi (`409 CONFLICT QUESTION_BANK_INSUFFICIENT`), còn chỗ lưu bài cho mọi thí sinh (`503 BUSY LIMIT_EXCEEDED`). Thành công: server chọn đề một lần, tạo bài ACTIVE cùng đề và cùng deadline cho mọi thí sinh (kể cả người offline), chuyển phòng sang RUNNING, ghi file, trả `200 OK STARTED` cho chủ phòng rồi gửi `EVENT EXAM_STARTED` cho từng thí sinh đang online theo thứ tự danh sách thành viên.
- Phòng vẫn RUNNING đến deadline dù mọi thí sinh đã nộp. Đến deadline, server chấm các bài còn ACTIVE thành EXPIRED, chuyển phòng sang FINISHED, ghi file, rồi gửi `EVENT RESULT` cho từng thí sinh đang online và cuối cùng `EVENT ROOM_FINISHED` cho chủ phòng và thí sinh đang online.
- `ROOM_RESULTS` chỉ dành cho chủ phòng (`403 FORBIDDEN NOT_OWNER` với người khác); phòng chưa FINISHED trả `409 CONFLICT ROOM_NOT_FINISHED`. Thí sinh xem điểm của mình bằng `RESULT`.

Quy tắc riêng của các lệnh bài làm:

- `PRACTICE` tạo bài 10 câu, 300 giây. Đang có hoạt động chưa kết thúc (ở M2: bài luyện tập ACTIVE) trả `409 CONFLICT ACTIVITY_CONFLICT`; ngân hàng có dưới 10 câu trả `409 CONFLICT QUESTION_BANK_INSUFFICIENT`. Server đã lưu đủ 5000 bài thì trả `503 BUSY LIMIT_EXCEEDED`.
- Với mọi lệnh có `<attempt_id>`: bài không tồn tại trả `404 NOT_FOUND ATTEMPT_NOT_FOUND`, bài của người khác trả `403 FORBIDDEN NOT_OWNER`.
- `ANSWER` với `question_id` không thuộc bài trả `400 BAD_REQUEST INVALID_ARGUMENT`. Bài ABORTED trả `409 CONFLICT ATTEMPT_ABORTED`.
- `RESULT` với bài còn ACTIVE hoặc bài phòng khi phòng chưa FINISHED trả `409 CONFLICT RESULT_NOT_AVAILABLE`, bài ABORTED trả `409 CONFLICT ATTEMPT_ABORTED`.
- `ATTEMPT_GET` trả khối bài làm cho mọi trạng thái; bài đã kết thúc có `remaining_sec` bằng 0.

## 4. Dòng dữ liệu trong khối

| Dòng | Dùng trong | Ý nghĩa |
| --- | --- | --- |
| `ROOM <room_id> <owner> <state> <question_count> <duration_sec> <member_count>` | `ROOM_LIST` | `state` là WAITING, RUNNING hoặc FINISHED. Trả mọi phòng, `room_id` giảm dần |
| `ATTEMPT <attempt_id> <mode> <room_id\|-> <status> <score>` | `ATTEMPT_LIST` | `mode` là PRACTICE hoặc ROOM. Trả mọi bài của mình, mới nhất trước |
| `R <username> <status> <score>` | `ROOM_RESULTS` | Sắp theo username |
| `Q <question_id> <saved_choice\|-> <text>\|<A>\|<B>\|<C>\|<D>` | Khối bài làm | Câu hỏi công khai, không có đáp án đúng |

`status` của bài là ACTIVE, SUBMITTED, EXPIRED hoặc ABORTED. `score` là `<correct>/<total>` khi đã được công bố, `PENDING` khi bài phòng đã chốt nhưng phòng chưa kết thúc, `-` khi bài còn ACTIVE hoặc ABORTED.

## 5. Khối bài làm

`PRACTICE`, `ATTEMPT_GET` và event `EXAM_STARTED` gửi đề theo cùng một mẫu:

```text
200 OK ATTEMPT <attempt_id> <status> <remaining_sec> <N>
Q <question_id> <saved_choice|-> <text>|<A>|<B>|<C>|<D>     (N dòng)
```

- `remaining_sec` tính bằng đồng hồ monotonic của server, làm tròn xuống; bằng 0 với bài đã kết thúc.
- Nội dung câu hỏi và lựa chọn không chứa `|`, `\r`, `\n` vì file câu hỏi dùng chính các ký tự này để tách trường và dòng.
- Không có lệnh hay response nào gửi đáp án đúng cho client.

Ví dụ:

```text
200 OK ATTEMPT 41 ACTIVE 300 2
Q 7 - TCP là giao thức hướng dòng hay hướng thông điệp?|Hướng dòng byte|Hướng thông điệp|Chỉ truyền văn bản|Không cần kết nối
Q 12 B Hàm nào chờ nhiều socket cùng lúc?|recv|poll|bind|listen
```

## 6. Nộp bài và deadline

`SUBMIT` chốt bài bằng các đáp án đã lưu bằng `ANSWER`. Client không gửi lại toàn bộ đáp án.

1. Kiểm tra bài thuộc người đang đăng nhập, nếu không trả `403 FORBIDDEN NOT_OWNER` hoặc `404 NOT_FOUND ATTEMPT_NOT_FOUND`.
2. Bài ACTIVE và trước deadline: chấm, chuyển SUBMITTED, ghi file rồi trả `200 OK FINAL <id> SUBMITTED <score>`. Luyện tập có điểm ngay; bài phòng trả `PENDING` cho đến khi phòng FINISHED.
3. Bài ACTIVE nhưng đã tới deadline: chấm bằng đáp án đã lưu, chuyển EXPIRED, trả `200 OK FINAL <id> EXPIRED <score>`. Bài luyện tập gửi thêm `EVENT RESULT`; bài phòng trả `PENDING` và nhận `EVENT RESULT` khi vòng timer kết thúc phòng. Nếu vòng timer đã chốt bài, SUBMIT chỉ trả lại FINAL như bước 4.
4. Bài đã SUBMITTED/EXPIRED: trả lại đúng dòng FINAL cũ, không chấm lại. Client có thể gửi lại SUBMIT khi mất response.
5. Bài ABORTED: trả `409 CONFLICT ATTEMPT_ABORTED`.

`ANSWER` sau deadline không sửa dữ liệu và trả `409 CONFLICT DEADLINE_EXCEEDED`; với bài đã chốt trả `409 CONFLICT ATTEMPT_FINALIZED`. Mốc so sánh là thời điểm server xử lý dòng hoàn chỉnh; bằng deadline là đã hết giờ.

## 7. Event

| Event | Người nhận và thời điểm |
| --- | --- |
| `EVENT ROOM_UPDATED <room_id> <state> <member_count>` | Chủ phòng và thành viên đang online sau JOIN, LEAVE. START và kết thúc phòng không gửi event này (đã có `STARTED`/`EXAM_STARTED` và `ROOM_FINISHED`) |
| `EVENT EXAM_STARTED <room_id> <attempt_id> <status> <remaining_sec> <N>` + N dòng `Q` | Từng thí sinh đang online, sau khi START tạo xong bài |
| `EVENT RESULT <attempt_id> <status> <correct>/<total>` | Chủ bài đang online: luyện tập hết giờ, hoặc mọi thí sinh khi phòng kết thúc (kể cả người đã nộp sớm) |
| `EVENT ROOM_FINISHED <room_id>` | Chủ phòng và thành viên đang online sau khi cả phòng đã chấm xong |

`EXAM_STARTED` có dạng:

```text
EVENT EXAM_STARTED 12 41 ACTIVE 300 10
Q ...                                                  (10 dòng)
```

Server không lưu event cho người offline. Khi đăng nhập lại, client dùng `ATTEMPT_LIST`, `ATTEMPT_GET`, `RESULT` để lấy trạng thái hiện tại.

## 8. Mã lý do lỗi

| Code | Mã lý do |
| --- | --- |
| 400 | `INVALID_ARGUMENT`, `UNKNOWN_COMMAND`, `LINE_TOO_LONG` |
| 401 | `AUTH_REQUIRED`, `INVALID_CREDENTIALS` |
| 403 | `NOT_OWNER`, `NOT_MEMBER` |
| 404 | `ROOM_NOT_FOUND`, `ATTEMPT_NOT_FOUND` |
| 409 | `ALREADY_LOGGED_IN`, `USERNAME_TAKEN`, `SESSION_EXISTS`, `ACTIVITY_CONFLICT`, `ROOM_NOT_WAITING`, `ROOM_FULL`, `ROOM_EMPTY`, `ROOM_NOT_FINISHED`, `ATTEMPT_FINALIZED`, `ATTEMPT_ABORTED`, `DEADLINE_EXCEEDED`, `RESULT_NOT_AVAILABLE`, `QUESTION_BANK_INSUFFICIENT` |
| 500 | `INTERNAL_ERROR` |
| 503 | `LIMIT_EXCEEDED` |

Server kiểm tra một lệnh theo thứ tự: tên lệnh không tồn tại trả `400 BAD_REQUEST UNKNOWN_COMMAND`; sai số tham số trả `400 BAD_REQUEST INVALID_ARGUMENT`; lệnh cần đăng nhập mà chưa đăng nhập trả `401 UNAUTHORIZED AUTH_REQUIRED`; sau đó mới tới kiểm tra riêng của từng lệnh. Sai username và sai mật khẩu đều trả `401 UNAUTHORIZED INVALID_CREDENTIALS`. Khi server đã đủ 128 kết nối, kết nối mới nhận `503 BUSY LIMIT_EXCEEDED` rồi bị đóng. Response lỗi không chứa đường dẫn hay dữ liệu nội bộ. Lỗi ghi file không làm lệnh thất bại: server ghi log `STORAGE_ERROR` và giữ dữ liệu trong RAM ([đặc tả dữ liệu](04-DU_LIEU.md#5-lưu-và-lỗi-ghi-file)).

## 9. Ví dụ phiên thi

H là chủ phòng, S là thí sinh, mỗi người một kết nối.

```text
H → LOGIN host hostpass1              H ← 200 OK LOGGED_IN 1 host
S → LOGIN student studpass1           S ← 200 OK LOGGED_IN 2 student
H → ROOM_CREATE 10 300                H ← 200 OK ROOM 12
S → ROOM_JOIN 12                      S ← 200 OK JOINED 12 1
                                      H ← EVENT ROOM_UPDATED 12 WAITING 1
                                      S ← EVENT ROOM_UPDATED 12 WAITING 1
H → ROOM_START 12                     H ← 200 OK STARTED 12 300
                                      S ← EVENT EXAM_STARTED 12 41 ACTIVE 300 10
                                      S ← Q 7 - ... (10 dòng)
S → ANSWER 41 7 A                     S ← 200 OK SAVED 41 7 A
S → SUBMIT 41                         S ← 200 OK FINAL 41 SUBMITTED PENDING
... hết 300 giây ...
                                      S ← EVENT RESULT 41 SUBMITTED 7/10
                                      S ← EVENT ROOM_FINISHED 12
                                      H ← EVENT ROOM_FINISHED 12
H → ROOM_RESULTS 12                   H ← 200 OK RESULTS 12 1
                                      H ← R student SUBMITTED 7/10
```

Có thể thử giao thức bằng tay với `nc 127.0.0.1 5500` vì mọi thông điệp đều là văn bản.
