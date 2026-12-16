// Quy tắc thời gian và điểm của bài làm. Không đọc đồng hồ, không đụng socket/DB:
// mọi hàm nhận now (ms, đồng hồ monotonic) qua tham số để test được biên deadline.
#ifndef QUIZ_ATTEMPTS_H
#define QUIZ_ATTEMPTS_H

#include <stddef.h>
#include <stdint.h>

#define PRACTICE_QUESTION_COUNT 10
#ifndef PRACTICE_DURATION_SEC
#define PRACTICE_DURATION_SEC 300
#endif
#define MAX_ACTIVE_ATTEMPTS 2048   // 32 phòng x 32 thí sinh + luyện tập

// Deadline của một bài ACTIVE. Chỉ có trong RAM vì đồng hồ monotonic
// không còn ý nghĩa sau khi server khởi động lại.
typedef struct {
    int attempt_id;
    int user_id;
    int64_t deadline_ms;
} attempt_timer;

typedef struct {
    attempt_timer items[MAX_ACTIVE_ATTEMPTS];
    int count;
} timer_list;

// Bằng deadline là đã hết giờ.
int deadline_passed(int64_t deadline_ms, int64_t now_ms);

// Số giây còn lại, làm tròn xuống, không âm.
int remaining_sec(int64_t deadline_ms, int64_t now_ms);

// Điểm hiển thị: "<correct>/<total>" khi đã công bố, "PENDING" khi bài đã chốt
// nhưng chưa được công bố (bài phòng, M4), "-" khi bài ACTIVE hoặc ABORTED.
void format_score(char *out, size_t size, const char *status, int correct, int total,
                  int published);

int timer_add(timer_list *timers, int attempt_id, int user_id, int64_t deadline_ms);  // -1 nếu đầy
attempt_timer *timer_find(timer_list *timers, int attempt_id);   // NULL nếu không có
void timer_remove(timer_list *timers, int attempt_id);

#endif
