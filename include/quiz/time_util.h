#ifndef QUIZ_TIME_UTIL_H
#define QUIZ_TIME_UTIL_H

#include <stdint.h>

typedef struct {
    int64_t (*read_ms)(void *context);
    void *context;
} QuizClock;

extern const QuizClock quiz_monotonic_clock;
extern const QuizClock quiz_realtime_clock;

static inline int64_t quiz_now(QuizClock clock)
{
    return clock.read_ms(clock.context);
}

#endif
