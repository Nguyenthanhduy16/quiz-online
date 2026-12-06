# Đặc tả giao thức Quiz Protocol v1

## 1. Transport và framing

- TCP, IPv4, port mặc định dự kiến 5500, có thể cấu hình bằng tham số.
- Một frame = `uint32_t payload_length` (4 byte big-endian/network byte order) + đúng N byte JSON UTF-8, không có ký tự NUL kết thúc hoặc newline bắt buộc.
- N trong 1-262144, tính theo **byte UTF-8**, không theo số ký tự. Phía gửi dùng `htonl`, phía nhận dùng `ntohl`; không gửi thẳng C struct do khác padding/endianness.
- Ví dụ framing: JSON `{"v":1}` có 7 byte, header hex `00 00 00 07`. Đây chỉ là ví dụ byte, không phải request hợp lệ.
- JSON top-level phải là object. Từ chối duplicate object key, NUL trong chuỗi, UTF-8 lỗi, nesting sâu hơn 16; không ép chuỗi thành số hoặc float thành integer.
- Unknown field ở envelope hoặc payload bị từ chối bằng `INVALID_ARGUMENT`, giúp phát hiện lỗi đánh máy. Mỗi op có whitelist trường theo tài liệu này.

Header không hợp lệ hoặc JSON/envelope hỏng đến mức không xác định được request ID: ghi log và đóng connection. Không quét tìm frame tiếp theo trong dữ liệu không tin cậy. Request có envelope hợp lệ nhưng op/data sai: trả response lỗi và giữ connection.

## 2. Envelope

Request gồm đúng `v`, `kind`, `id`, `op`, `data`:

```json
{"v":1,"kind":"REQUEST","id":1,"op":"ROOM_JOIN","data":{"room_id":12}}
```

Response thành công gồm `v`, `kind`, `id`, `op`, `ok`, `data`; lỗi có `error` thay cho `data`:

```json
{"v":1,"kind":"RESPONSE","id":1,"op":"ROOM_JOIN","ok":true,"data":{"room_id":12,"state":"WAITING","participant_count":1}}
```

```json
{"v":1,"kind":"RESPONSE","id":1,"op":"ROOM_JOIN","ok":false,"error":{"code":"ROOM_NOT_WAITING","message":"Phòng đã bắt đầu hoặc kết thúc."}}
```

Event không có request ID, gồm `v`, `kind`, `seq`, `event`, `data`:

```json
{"v":1,"kind":"EVENT","seq":1,"event":"ROOM_UPDATED","data":{"room_id":12,"state":"WAITING","participant_count":2}}
```

- `v` luôn là integer 1. Version khác: nếu envelope đọc được thì trả `UNSUPPORTED_VERSION` rồi đóng sau khi flush có giới hạn thời gian 1 giây.
- `id` là integer 1-2147483647, tăng nghiêm ngặt trong một connection; reconnect bắt đầu lại từ 1. ID lặp/giảm là lỗi protocol, đóng kết nối để tránh ghép nhầm response. Hết miền ID thì reconnect.
- Response luôn echo ID/op của request. Op không tồn tại trả `UNKNOWN_OPERATION`.
- `seq` tăng từ 1 theo từng connection; không dùng để replay qua reconnect. Nguồn sự thật sau reconnect là GET/list.
- Request được xử lý theo thứ tự frame. Response đồng bộ được enqueue theo thứ tự xử lý. REGISTER/LOGIN chờ worker nên response cho PING, QUIT hoặc một command bị từ chối vì AUTH_PENDING có thể đến trước response auth. Client gửi nhiều request phải ghép response theo `id`; QUIT có thể đóng kết nối trước khi job auth hoàn tất. Event có thể xen giữa các response. Trong cùng một handler, response cho người gọi được enqueue trước event do handler đó tạo ra cho chính họ.
- V1 client chính thức chỉ giữ một request đang chờ; server vẫn phải parse đúng nhiều request đã được gộp trong stream.
- `message` phục vụ người đọc, client xử lý theo `error.code`, không so khớp câu tiếng Việt.

## 3. Các kiểu dữ liệu dùng chung

ID tài nguyên là integer dương trong miền an toàn JSON 1-9007199254740991; server không sinh vượt miền này. Mọi timestamp `*_at_ms`/`ends_at_ms` là integer UTC Unix milliseconds; `remaining_ms >= 0` dựa trên monotonic ở server. `duration_sec` là integer giây.

Các schema sau mô tả payload công khai; dấu `?` nghĩa là trường có thể bỏ qua, không phải ký tự trong JSON:

```text
User = { user_id, username }
RoomSummary = {
  room_id, owner_username, state, question_count, duration_sec,
  participant_count, started_at_ms: integer|null, ends_at_ms: integer|null,
  finish_reason: null|"DEADLINE"|"SERVER_RESTART"
}
Question = { question_id, ordinal, text, options: {A: string, B: string, C: string, D: string} }
SavedAnswer = { question_id, choice: "A"|"B"|"C"|"D" }
AttemptSummary = {
  attempt_id, mode: "PRACTICE"|"ROOM", room_id: integer|null,
  status: "ACTIVE"|"SUBMITTED"|"EXPIRED"|"ABORTED",
  question_count, started_at_ms, ends_at_ms
}
AttemptView = {
  ...AttemptSummary, remaining_ms, questions: [Question], answers: [SavedAnswer],
  result_available: boolean
}
Receipt = { attempt_id, status, finalized_at_ms, result_available: boolean }
Result = {
  attempt_id, room_id: integer|null, status, correct_count: integer|null,
  question_count, finalized_at_ms, reason: null|"SERVER_RESTART"
}
```

`AttemptView` có thể trả cả bài đã kết thúc cho chính thí sinh, nhưng không có `correct_choice`/đáp án đúng. `remaining_ms` bằng 0 với bài terminal, kể cả SUBMITTED trong phòng vẫn đang RUNNING; `ends_at_ms` vẫn giữ deadline chung của phòng. `Receipt` không chứa số đúng. ABORTED có `correct_count = null`. Lấy điểm chỉ qua RESULT_GET hoặc RESULT_AVAILABLE sau khi đủ điều kiện công bố.

## 4. Danh sách command

`{}` nghĩa là object rỗng. Phân trang có `offset` mặc định 0, `limit` mặc định 20, miền 1-50; trả `items`, `next_offset` (integer hoặc null). Kiểm tra quyền trước khi truy vấn/phân trang để không lộ dữ liệu.

| Op | Data request | Data response thành công | Điều kiện riêng |
| --- | --- | --- | --- |
| PING | `{}` | `{server_time_ms}` | Mọi trạng thái, kể cả AUTH_PENDING |
| REGISTER | `{username, password}` | `{user: User}` | Khách, kiểm tra username/password theo yêu cầu |
| LOGIN | `{username, password}` | `{user: User, active_context}` | Khách; active_context là null hoặc object mô tả dưới đây |
| LOGOUT | `{}` | `{logged_out:true}` | Đã login; không hủy bài/phòng |
| QUIT | `{}` | `{closing:true}` | Flush tối đa 1 giây rồi đóng; không có tác dụng rời phòng |
| ROOM_CREATE | `{question_count, duration_sec}` | `{room: RoomSummary}` | Đã login, rảnh, đủ tài nguyên |
| ROOM_LIST | `{offset?, limit?}` | `{items:[RoomSummary], next_offset}` | Đã login; sắp theo room_id giảm dần |
| ROOM_GET | `{room_id}` | `{room:RoomSummary, participants?, attempt_id?}` | Người ngoài chỉ xem phòng WAITING; thành viên/chủ phòng xem phòng của mình ở mọi trạng thái |
| ROOM_JOIN | `{room_id}` | `{room_id, state, participant_count}` | WAITING và còn chỗ; cùng thành viên gọi lặp trả trạng thái hiện có khi còn WAITING |
| ROOM_LEAVE | `{room_id}` | `{room_id, left:true}` | Chỉ thí sinh của phòng WAITING; gọi lặp khi không còn thuộc phòng trả NOT_A_MEMBER |
| ROOM_START | `{room_id}` | `{room_id, state:"RUNNING", started_at_ms, ends_at_ms}` | Chỉ chủ phòng WAITING, có ít nhất một thí sinh |
| PRACTICE_START | `{}` | `{attempt:AttemptView}` | Đã login, rảnh; preset 10 câu/300 giây |
| ATTEMPT_LIST | `{offset?, limit?}` | `{items:[AttemptSummary], next_offset}` | Chỉ bài của mình, sắp attempt_id giảm dần |
| ATTEMPT_GET | `{attempt_id}` | `{attempt:AttemptView}` | Chỉ chủ sở hữu bài, dùng khôi phục sau reconnect |
| ANSWER_SET | `{attempt_id, question_id, choice}` | `{attempt_id, question_id, choice, saved:true}` | Bài của mình ACTIVE, trước deadline; choice A-D hoặc null để xóa |
| ATTEMPT_SUBMIT | `{attempt_id, answers:[SavedAnswer]}` | `{receipt:Receipt, result?:Result}` | Bài của mình; xử lý chốt/lặp theo mục 5 |
| RESULT_GET | `{attempt_id}` | `{result:Result}` | Bài của mình; luyện tập kết thúc hoặc phòng FINISHED |
| ROOM_RESULTS | `{room_id, offset?, limit?}` | `{room_id, items:[{user:User, result:Result}], next_offset}` | Chủ phòng FINISHED; sắp theo user_id tăng dần |

`active_context` trong LOGIN:

```text
null
{kind:"OWNED_ROOM", room_id, state}
{kind:"ROOM_MEMBER", room_id, state, attempt_id:integer|null}
{kind:"PRACTICE", attempt_id}
```

Trong M1, LOGIN trả `active_context: null`. Với những lệnh phòng/bài trong bảng, khách nhận `AUTH_REQUIRED`; phiên đã đăng nhập nhận `UNKNOWN_OPERATION` cho đến khi mốc triển khai lệnh tương ứng hoàn thành.

ROOM_GET: chỉ chủ phòng và các thành viên được thấy `participants: [{user:User, online:boolean}]`; thành viên có bài nhận `attempt_id` của mình, không nhận ID bài người khác. Chủ phòng không nhận attempt_id của thí sinh qua endpoint này. Người ngoài không thấy hai trường này. Xem điểm người khác chỉ dùng ROOM_RESULTS với quyền chủ phòng.

## 5. Ngữ nghĩa nộp bài và lỗi tại deadline

1. Xác thực phiên/quyền với attempt, kiểm tra cấu trúc `answers`: không trùng question_id, chỉ ID thuộc bài, choice A-D, tối đa question_count.
2. Nếu bài còn ACTIVE và trước deadline: transaction thay toàn bộ answers, chấm, chuyển SUBMITTED, commit rồi trả receipt. Luyện tập kèm `result`; phòng đang RUNNING không kèm điểm.
3. Nếu ACTIVE nhưng đã đến deadline: finalize EXPIRED từ answers đã lưu trước đó rồi trả receipt EXPIRED; payload muộn không được lưu. Có thể kèm result nếu đã được công bố. Nếu transaction finalize lỗi, trả lỗi lưu trữ và không báo đã chốt thành công.
4. Nếu đã SUBMITTED/EXPIRED: request hợp lệ trả receipt cũ, bỏ qua việc thay answers; có thể kèm result nếu được công bố. Đây là cơ chế retry khi mất ACK; dùng request ID mới.
5. Nếu ABORTED: trả `ATTEMPT_ABORTED`, có thể xem trạng thái/lý do bằng GET; không tạo điểm mới.

Nếu timer đã chốt EXPIRED trước khi submit đến handler, bước 4 áp dụng và vẫn trả cùng receipt EXPIRED. Response không phụ thuộc vào việc timer hay request phát hiện hết giờ trước. Client xử lý status server là quyết định cuối, không suy ra đã SUBMITTED chỉ vì `ok:true`; thông báo rõ rằng bài đã hết giờ và được chấm bằng đáp án lưu trước đó.

ANSWER_SET sau deadline không sửa dữ liệu: bài hết giờ/EXPIRED trả `DEADLINE_EXCEEDED`; SUBMITTED trả `ATTEMPT_FINALIZED`; ABORTED trả `ATTEMPT_ABORTED`. Nếu cần finalize nhưng lưu trữ đang lỗi thì trả lỗi lưu trữ, vẫn không nhận đáp án muộn.

## 6. Event server chủ động

| Event | Data | Người nhận và thời điểm |
| --- | --- | --- |
| ROOM_UPDATED | `{room_id, state, participant_count}` | Chủ phòng và thành viên đang online khi JOIN/LEAVE/START/kết thúc; không broadcast tới mọi tài khoản |
| EXAM_STARTED | `{room_id, attempt:AttemptView}` | Từng thí sinh online, sau commit start; chứa đầy đủ câu hỏi công khai |
| ATTEMPT_FINALIZED | `{receipt:Receipt}` | Chủ bài đang online khi hết giờ; submit chủ động đã có response nên không cần event trùng |
| RESULT_AVAILABLE | `{result:Result}` | Chủ bài online: luyện tập hết giờ; hoặc mọi thí sinh khi phòng kết thúc, kể cả đã nộp sớm |
| ROOM_FINISHED | `{room_id, finish_reason}` | Chủ phòng và thành viên online sau khi toàn phòng đã commit; chủ phòng dùng ROOM_RESULTS |

Không bắt buộc event đối với PRACTICE_START vì response đã có đề, cũng không yêu cầu client ACK event. Event không được lưu vào queue vô hạn để chờ người offline. Khi reconnect, dùng LOGIN active_context, ROOM_GET, ATTEMPT_LIST/GET và RESULT_GET. Mỗi connection chỉ nhận sự kiện của chính mình và phòng mình tham gia/tổ chức.

## 7. Mã lỗi

| Code | Ý nghĩa |
| --- | --- |
| INVALID_ARGUMENT | Thiếu/sai kiểu/range/trường lạ, danh sách câu hỏi trùng hoặc choice không hợp lệ |
| UNKNOWN_OPERATION / UNSUPPORTED_VERSION | Op/version chưa hỗ trợ |
| AUTH_REQUIRED / ALREADY_AUTHENTICATED / AUTH_PENDING | Sai trạng thái phiên cho command |
| INVALID_CREDENTIALS / USERNAME_TAKEN / SESSION_EXISTS | Sai đăng nhập, username trùng, tài khoản đang có phiên |
| FORBIDDEN | Không có quyền trên tài nguyên tồn tại |
| NOT_FOUND | Không có room/attempt tương ứng |
| ACTIVITY_CONFLICT | Tài khoản đang có hoạt động chưa kết thúc |
| ROOM_NOT_WAITING / ROOM_NOT_FINISHED / ROOM_FULL / ROOM_EMPTY | Sai trạng thái/cấu hình phòng để thao tác |
| NOT_A_MEMBER | Không phải thí sinh của phòng cần rời |
| QUESTION_BANK_INSUFFICIENT | Không đủ câu hỏi hợp lệ đang hoạt động |
| ATTEMPT_FINALIZED / ATTEMPT_ABORTED / DEADLINE_EXCEEDED | Không còn được sửa hoặc nộp bài |
| RESULT_NOT_AVAILABLE | Bài chưa kết thúc hoặc phòng chưa công bố |
| LIMIT_EXCEEDED / SERVER_BUSY | Quá giới hạn phòng, kết nối hoặc queue auth |
| STORAGE_BUSY / STORAGE_ERROR / INTERNAL_ERROR | Không thể hoàn thành do lỗi lưu trữ/nội bộ |

Trường hợp quá số connection có thể đóng ngay sau accept thay vì gửi lỗi vì chưa có request ID. Lỗi không trả stack trace, SQL, hash mật khẩu hoặc đường dẫn nội bộ.

## 8. Ví dụ phiên thi rút gọn

Các dòng dưới đây là JSON payload để đọc; khi chạy, **mỗi dòng đều phải được thêm header 4 byte độ dài**. Các connection H (host) và S (student) có chuỗi ID riêng. Ví dụ lược bỏ response thành công không liên quan.

```text
H -> LOGIN          {"username":"host","password":"demo-host-pass"}       id=1
S -> LOGIN          {"username":"student","password":"demo-student-pass"} id=1
H -> ROOM_CREATE    {"question_count":10,"duration_sec":300}              id=2
S -> ROOM_JOIN      {"room_id":12}                                      id=2
H <- ROOM_UPDATED   {"room_id":12,"state":"WAITING","participant_count":1}
H -> ROOM_START     {"room_id":12}                                      id=3
S <- EXAM_STARTED   {"room_id":12,"attempt":{... đầy đủ đề ...}}
S -> ANSWER_SET     {"attempt_id":41,"question_id":7,"choice":"A"}      id=3
S -> ATTEMPT_SUBMIT {"attempt_id":41,"answers":[{"question_id":7,"choice":"A"}]} id=4
S <- RESPONSE       receipt SUBMITTED; result_available=false; chưa có điểm
... đến deadline, server kết thúc phòng ...
S <- RESULT_AVAILABLE result của attempt 41
H <- ROOM_FINISHED    {"room_id":12,"finish_reason":"DEADLINE"}
H -> ROOM_RESULTS    {"room_id":12}                                    id=4
```

Không dùng các dòng rút gọn có `...` làm fixture máy. M0 phải tạo fixture JSON đầy đủ, tính lại header theo byte UTF-8 và dùng chung cho test C/Python.
