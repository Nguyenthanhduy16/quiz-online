#include "quiz/attempts.h"

#include <stdio.h>
#include <string.h>

int deadline_passed(int64_t deadline_ms, int64_t now_ms)
{
    return now_ms >= deadline_ms;
}

int remaining_sec(int64_t deadline_ms, int64_t now_ms)
{
    if (deadline_passed(deadline_ms, now_ms)) {
        return 0;
    }
    return (int)((deadline_ms - now_ms) / 1000);
}

void format_score(char *out, size_t size, const char *status, int correct, int total,
                  int published)
{
    int finalized = strcmp(status, "SUBMITTED") == 0 || strcmp(status, "EXPIRED") == 0;
    if (!finalized) {
        snprintf(out, size, "-");
    } else if (!published) {
        snprintf(out, size, "PENDING");
    } else {
        snprintf(out, size, "%d/%d", correct, total);
    }
}
