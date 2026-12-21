// Unit test cho attempts.c: biên deadline, giây còn lại, điểm hiển thị (SUB-04, PRA-01).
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

int main(void)
{
    test_deadline_boundary();
    test_remaining_sec();
    test_format_score();
    if (failures == 0) {
        printf("test_attempts: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
