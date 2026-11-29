#include "quiz/time_util.h"

#include <stdlib.h>
#include <time.h>

static int64_t clock_ms(clockid_t clock)
{
    struct timespec now;
    if (clock_gettime(clock, &now) != 0) {
        abort();
    }
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int64_t monotonic_ms(void *context)
{
    (void)context;
    return clock_ms(CLOCK_MONOTONIC);
}

static int64_t realtime_ms(void *context)
{
    (void)context;
    return clock_ms(CLOCK_REALTIME);
}

const QuizClock quiz_monotonic_clock = {monotonic_ms, NULL};
const QuizClock quiz_realtime_clock = {realtime_ms, NULL};
