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

int timer_add(timer_list *timers, int attempt_id, int user_id, int64_t deadline_ms)
{
    if (timers->count == MAX_ACTIVE_ATTEMPTS) {
        return -1;
    }
    attempt_timer *timer = &timers->items[timers->count++];
    timer->attempt_id = attempt_id;
    timer->user_id = user_id;
    timer->deadline_ms = deadline_ms;
    return 0;
}

attempt_timer *timer_find(timer_list *timers, int attempt_id)
{
    for (int i = 0; i < timers->count; i++) {
        if (timers->items[i].attempt_id == attempt_id) {
            return &timers->items[i];
        }
    }
    return NULL;
}

void timer_remove(timer_list *timers, int attempt_id)
{
    attempt_timer *timer = timer_find(timers, attempt_id);
    if (timer != NULL) {
        *timer = timers->items[--timers->count];   // thứ tự không quan trọng: đưa phần tử cuối vào chỗ trống
    }
}
