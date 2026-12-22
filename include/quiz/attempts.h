// Quy tắc thời gian và điểm của bài làm. Không đọc đồng hồ: mọi hàm nhận now
// (ms, đồng hồ monotonic) qua tham số để test được biên deadline.
#ifndef QUIZ_ATTEMPTS_H
#define QUIZ_ATTEMPTS_H

#include <stddef.h>
#include <stdint.h>

#define PRACTICE_QUESTION_COUNT 10
#ifndef PRACTICE_DURATION_SEC
#define PRACTICE_DURATION_SEC 300
#endif

// Thời lượng phòng cho phép. Test tích hợp build bản server hạ mức tối thiểu để không phải chờ 30 giây.
#ifndef ROOM_MIN_DURATION_SEC
#define ROOM_MIN_DURATION_SEC 30
#endif
#define ROOM_MAX_DURATION_SEC 7200

// Bằng deadline là đã hết giờ.
int deadline_passed(int64_t deadline_ms, int64_t now_ms);

// Số giây còn lại, làm tròn xuống, không âm.
int remaining_sec(int64_t deadline_ms, int64_t now_ms);

// Điểm hiển thị: "<correct>/<total>" khi đã công bố, "PENDING" khi bài đã chốt
// nhưng chưa được công bố (bài phòng, M4), "-" khi bài ACTIVE hoặc ABORTED.
void format_score(char *out, size_t size, const char *status, int correct, int total,
                  int published);

#endif
