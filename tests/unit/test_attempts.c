// Unit test cho attempts.c: biên deadline, giây còn lại, điểm hiển thị, bảng deadline (SUB-04, PRA-01).
#include "quiz/attempts.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                            \
            failures++;                                                     \
        }                                                                   \
    } while (0)

static void test_deadline_boundary(void)
{
    // SUB-04: chỉ thời điểm trước deadline được lưu/nộp; bằng deadline là hết giờ.
    const int64_t deadline = 1000000;
    CHECK(!deadline_passed(deadline, deadline - 1));
    CHECK(deadline_passed(deadline, deadline));
    CHECK(deadline_passed(deadline, deadline + 1));
}

static void test_remaining_sec(void)
{
    const int64_t start = 5000;
    const int64_t deadline = start + PRACTICE_DURATION_SEC * 1000;
    CHECK(remaining_sec(deadline, start) == 300);   // PRA-01: ngay khi tạo bài
    CHECK(remaining_sec(deadline, start + 1) == 299);   // làm tròn xuống
    CHECK(remaining_sec(deadline, deadline - 1000) == 1);
    CHECK(remaining_sec(deadline, deadline - 1) == 0);
    CHECK(remaining_sec(deadline, deadline) == 0);
    CHECK(remaining_sec(deadline, deadline + 5000) == 0);   // không âm
}

static void test_format_score(void)
{
    char out[32];
    format_score(out, sizeof(out), "ACTIVE", -1, 10, 1);
    CHECK(strcmp(out, "-") == 0);
    format_score(out, sizeof(out), "ABORTED", -1, 10, 1);
    CHECK(strcmp(out, "-") == 0);
    format_score(out, sizeof(out), "SUBMITTED", 6, 10, 1);
    CHECK(strcmp(out, "6/10") == 0);
    format_score(out, sizeof(out), "EXPIRED", 0, 10, 1);
    CHECK(strcmp(out, "0/10") == 0);
    format_score(out, sizeof(out), "SUBMITTED", 7, 10, 0);   // bài phòng chưa công bố
    CHECK(strcmp(out, "PENDING") == 0);
}

static timer_list timers;   // static: mảng 2048 phần tử

static void test_timer_list(void)
{
    CHECK(timers.count == 0);
    CHECK(timer_find(&timers, 1) == NULL);
    CHECK(timer_add(&timers, 1, 10, 100) == 0);
    CHECK(timer_add(&timers, 2, 20, 200) == 0);
    CHECK(timer_add(&timers, 3, 30, 300) == 0);

    attempt_timer *timer = timer_find(&timers, 2);
    CHECK(timer != NULL && timer->user_id == 20 && timer->deadline_ms == 200);

    timer_remove(&timers, 1);
    CHECK(timers.count == 2);
    CHECK(timer_find(&timers, 1) == NULL);
    CHECK(timer_find(&timers, 3) != NULL && timer_find(&timers, 3)->deadline_ms == 300);
    timer_remove(&timers, 99);   // không có: không đổi gì
    CHECK(timers.count == 2);

    timers.count = 0;
    for (int i = 0; i < MAX_ACTIVE_ATTEMPTS; i++) {
        CHECK(timer_add(&timers, i + 1, 1, 0) == 0);
    }
    CHECK(timer_add(&timers, MAX_ACTIVE_ATTEMPTS + 1, 1, 0) == -1);
    timer_remove(&timers, MAX_ACTIVE_ATTEMPTS);   // phần tử cuối
    CHECK(timers.count == MAX_ACTIVE_ATTEMPTS - 1);
    CHECK(timer_find(&timers, MAX_ACTIVE_ATTEMPTS) == NULL);
}

int main(void)
{
    test_deadline_boundary();
    test_remaining_sec();
    test_format_score();
    test_timer_list();
    if (failures == 0) {
        printf("test_attempts: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
