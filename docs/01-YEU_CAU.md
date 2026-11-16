# Đặc tả yêu cầu v1

Tham chiếu [đề bài](../DE_BAI.md), [giả định thiết kế](00-CO_SO_VA_QUYET_DINH.md). Các mã FR được dùng để nối yêu cầu với công việc và kiểm thử.

## 1. Tác nhân và quyền

- Khách: đã kết nối, chưa đăng nhập.
- Người dùng: tài khoản đăng nhập trên kết nối hiện tại.
- Chủ phòng: người tạo phòng, chỉ có quyền quản lý phòng mình tạo.
- Thí sinh: người đã tham gia phòng khi phòng còn chờ.

Vai trò chủ phòng/thí sinh phụ thuộc tài nguyên, không phải loại tài khoản cố định. Server suy ra `user_id` từ phiên; không tin `user_id`/`owner_id` do client gửi.

| Thao tác | Khách | Người dùng không thuộc phòng | Thí sinh của phòng | Chủ phòng |
| --- | --- | --- | --- | --- |
| Đăng ký, đăng nhập | Có | Phải logout trước | Phải logout trước | Phải logout trước |
| Ping, ngắt kết nối | Có | Có | Có | Có |
| Xem danh sách phòng | Không | Có | Có | Có |
| Tạo phòng/luyện tập | Không | Có nếu đang rảnh | Không khi hoạt động chưa kết thúc | Không khi phòng chưa kết thúc |
| Tham gia phòng chờ | Không | Có nếu đang rảnh | Lặp lại cùng phòng trả trạng thái hiện có | Không tham gia phòng mình |
| Xem chi tiết phòng | Không | Chỉ thông tin công khai của phòng chờ | Có | Có |
| Bắt đầu thi | Không | Không | Không | Có khi phòng WAITING và có thí sinh |
| Gửi đáp án/nộp bài | Không | Không | Chỉ bài của mình còn ACTIVE | Không |
| Xem kết quả phòng | Không | Không | Chỉ kết quả của mình khi FINISHED | Bảng điểm khi FINISHED |

Người dùng có thể xem metadata công khai của mọi phòng trong danh sách: ID, chủ phòng, số câu, thời lượng, số thí sinh và trạng thái. Không lộ câu hỏi, đáp án, danh sách tài khoản hoặc điểm qua API công khai.

## 2. Yêu cầu chức năng và điều kiện nghiệm thu

| ID | Yêu cầu | Điều kiện đạt |
| --- | --- | --- |
| FR-01 | Xử lý truyền dòng | Nhận đúng frame chia nhỏ/gộp; không thực thi frame chưa đủ; gửi đủ dù `send()` trả thiếu |
| FR-02 | I/O server phục vụ nhiều client | Client chậm hoặc im lặng không chặn nhận kết nối, event và deadline của client khác |
| FR-03 | Đăng ký và quản lý tài khoản | Username duy nhất, kiểm tra đầu vào, lưu bền vững; DB không có mật khẩu rõ |
| FR-04 | Đăng nhập và quản lý phiên | Đúng mật khẩu mới đăng nhập; một phiên online/tài khoản; logout/đóng kết nối giải phóng phiên |
| FR-05 | Kiểm soát quyền truy cập | Kiểm tra phiên và quan hệ với phòng/bài trên mọi command; lỗi không làm đổi dữ liệu |
| FR-06 | Luyện tập | Server cấp preset đề/thời gian; nhận đáp án; nộp sớm/hết giờ cho số câu đúng |
| FR-07 | Tạo phòng thi | Server lưu chủ phòng, số câu, thời lượng; từ chối cấu hình không hợp lệ hoặc không đủ câu hỏi |
| FR-08 | Xem danh sách phòng | Liệt kê WAITING/RUNNING/FINISHED và thông tin công khai, có phân trang |
| FR-09 | Tham gia phòng | Chỉ vào phòng WAITING, còn chỗ, tài khoản rảnh; không ghi thành viên trùng |
| FR-10 | Bắt đầu bài thi | Chủ phòng chủ động start; chốt danh sách và đề; server gửi đề đến thí sinh đang kết nối |
| FR-11 | Nộp bài | Nộp trước deadline hoặc tự chấm lúc hết giờ; chỉ chốt kết quả một lần; nộp lặp không thay điểm |
| FR-12 | Xem kết quả | Sau khi phòng kết thúc, thí sinh xem số đúng/tổng câu của mình; chủ phòng xem bảng điểm |
| FR-13 | Ghi log | Ghi kết nối, auth, phòng, bắt đầu, nộp, hết giờ và lỗi; có thời gian, request và actor; không lộ bí mật |

### FR-03/04: Tài khoản và phiên

- Username khớp `[a-z0-9_]{3,32}`, phân biệt duy nhất theo đúng chuỗi này.
- Mật khẩu từ 8 đến 128 byte UTF-8; không trim hoặc tự chuẩn hóa. Không cho byte NUL.
- Đăng ký thành công không tự đăng nhập. Sai username hoặc mật khẩu đều trả `INVALID_CREDENTIALS`.
- Phiên gắn với kết nối TCP, không dùng token gửi lại mỗi command. Reconnect phải đăng nhập lại.
- Logout được phép cả khi có hoạt động: bài/phòng vẫn tồn tại, thời gian vẫn chạy; client quay về trạng thái khách.
- Đứt mạng chưa được phát hiện có thể giữ phiên đến khi hết heartbeat timeout; chưa hỗ trợ cưỡng chế lấy lại phiên từ kết nối khác.

### FR-06: Luyện tập

1. Người dùng rảnh yêu cầu bắt đầu; server chọn ngẫu nhiên 10 câu không trùng, snapshot đáp án đúng ở server.
2. Server trả `attempt_id`, câu hỏi công khai, thời gian và deadline; bắt đầu tính giờ tại server khi transaction tạo bài thành công.
3. Mỗi lần chọn đáp án, client gửi lưu; chỉ đáp án đã được server xác nhận mới bảo đảm được tính khi mất kết nối.
4. Nộp sớm dùng một bản đầy đủ các đáp án cuối cùng. Hết giờ dùng bản đã lưu.
5. Server trả số đúng/tổng câu ngay sau khi kết thúc; có thể xem lại qua danh sách bài của mình.

### FR-07/09/10: Phòng thi

- Cấu hình v1: 1-50 câu, 30-7200 giây, tối đa 32 thí sinh/phòng. Kiểm tra đủ câu đang hoạt động lúc tạo và kiểm tra lại lúc start.
- Tạo phòng đặt chủ phòng vào vai trò tổ chức, không tự tạo bài thi cho chủ phòng.
- Chủ phòng sở hữu tối đa một phòng WAITING/RUNNING; thí sinh có tối đa một membership chưa kết thúc; các điều kiện này loại trừ luyện tập ACTIVE.
- Thành viên có thể rời phòng khi WAITING; không rời hoặc đổi sang phòng khác khi RUNNING. Đóng chương trình không xóa membership.
- Chủ phòng start được khi có ít nhất một thí sinh đã tham gia, kể cả thí sinh đang offline. Chủ phòng không cần thi, không được gửi đáp án thay.
- Start chốt một bộ câu hỏi, thứ tự và thứ tự lựa chọn giống nhau cho cả phòng. Không lấy đề/đáp án đúng từ client.
- Start tạo bài ACTIVE cho toàn bộ danh sách đã chốt trong một transaction; chỉ sau commit mới phát event đề thi.
- Thành viên offline có thể login lại và lấy bài hiện có. Đây là khôi phục membership đã có, không cho người ngoài JOIN vào phòng RUNNING.
- Mọi bài trong phòng dùng cùng thời điểm bắt đầu và kết thúc, không cộng bù thời gian truyền mạng hoặc reconnect.

### FR-11/12: Đáp án, nộp bài và kết quả

- Đáp án là A/B/C/D; gửi `null` để bỏ chọn. Chỉ chấp nhận question thuộc snapshot bài.
- `ANSWER_SET` lưu từng câu; `ATTEMPT_SUBMIT` chứa bản đầy đủ đáp án cuối, thay toàn bộ bản đã lưu trong cùng transaction chốt bài. Câu không có trong bản cuối được coi là chưa chọn.
- Mốc nhận là lúc server bắt đầu xử lý command hoàn chỉnh và hợp lệ. Chỉ cập nhật khi `now_monotonic < deadline`; bằng deadline là hết giờ. Không dùng thời gian client tự khai.
- Server kiểm tra deadline trước mỗi command. Payload đến một phần trước deadline nhưng hoàn chỉnh sau deadline vẫn là nộp muộn.
- Khi hết giờ, server chốt bài ACTIVE bằng đáp án đã lưu với trạng thái EXPIRED; trả thông báo kết quả cho người đang online. Người offline xem lại sau login.
- Bài SUBMITTED/EXPIRED không cho sửa; nộp lại trả receipt cũ, không thay đáp án hoặc chấm lại, kể cả reconnect.
- Mỗi câu đúng được 1, sai/bỏ trống được 0, không có điểm âm; `correct_count` và `question_count` là kết quả chính.
- Luyện tập công bố ngay. Thi phòng chỉ công bố khi phòng FINISHED; receipt nộp sớm không chứa điểm hoặc đáp án đúng.
- Phòng vẫn RUNNING đến deadline dù mọi người đã nộp; đến deadline vẫn phát thông báo cho cả người đã nộp sớm.
- Không có API trả đáp án đúng trong v1. Chủ phòng chỉ thấy bảng điểm, không thấy mật khẩu hoặc đáp án chi tiết của từng thí sinh.

## 3. Máy trạng thái

```mermaid
stateDiagram-v2
    [*] --> WAITING: tạo phòng
    WAITING --> RUNNING: chủ phòng start + có thí sinh
    RUNNING --> FINISHED: đến deadline
    RUNNING --> FINISHED: khởi động lại / reason SERVER_RESTART
```

```mermaid
stateDiagram-v2
    [*] --> ACTIVE: tạo bài luyện tập / start phòng
    ACTIVE --> SUBMITTED: nộp trước deadline
    ACTIVE --> EXPIRED: deadline / chấm đáp án đã lưu
    ACTIVE --> ABORTED: server khởi động lại
    SUBMITTED --> ABORTED: phòng bị restart trước công bố
```

- SUBMITTED và EXPIRED là kết quả đã chấm. ABORTED có `correct_count = null` và lý do; không xem là bài được 0 điểm.
- Với phòng RUNNING bị ngắt bởi restart, toàn bộ bài của phòng, kể cả đã SUBMITTED nhưng chưa công bố, chuyển ABORTED để không công bố kết quả của một kỳ thi bị gián đoạn. Các phòng FINISHED trước đó không đổi.
- Mất kết nối/logout không chuyển trạng thái bài/phòng. Phòng WAITING được giữ qua restart; chủ phòng login lại có thể tiếp tục quản lý.
- Trạng thái kết nối: GUEST → AUTH_PENDING → AUTHENTICATED → GUEST khi logout; kết nối có thể đóng từ mọi trạng thái.

## 4. Chất lượng và giới hạn v1

Các giá trị dưới đây là mục tiêu do dự án đặt ra, không phải số liệu đã đo hay yêu cầu trong ảnh.

| Hạng mục | Mục tiêu/giới hạn |
| --- | --- |
| Kết nối đồng thời | Tối đa 128 kết nối |
| Phòng chưa kết thúc | Tối đa 32 phòng WAITING/RUNNING |
| Frame | Payload JSON 1-262144 byte; 4 byte header không tính vào giới hạn |
| Input/output queue | Giới hạn theo spec kiến trúc, không tăng vô hạn |
| Deadline | Trong tải nghiệm thu, phát sinh kết thúc trong tối đa 500 ms sau deadline |
| Độ trễ | p95 command nhỏ dưới 200 ms trên localhost, 32 client đã login; không tính hash login và truyền toàn bộ đề |
| Tính bền vững | Đăng ký, đáp án đã ACK, kết quả đã chốt và phòng đã tạo phải còn sau restart |
| Bộ nhớ | Không có lỗi truy cập khi chạy bộ kiểm thử với sanitizer; không rò kết nối/buffer qua nhiều vòng demo |
| Tương thích | Biên dịch/chạy nghiệm thu trên Linux; UTF-8 tiếng Việt trong nội dung câu hỏi |

Phải đo và ghi cấu hình máy, mức tải, kết quả ở M6. Nếu chưa đạt, ghi đúng giới hạn thực tế và sửa trước nghiệm thu; không đổi mục tiêu thành kết quả đã đạt.
