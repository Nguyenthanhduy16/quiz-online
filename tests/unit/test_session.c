#include "quiz/auth.h"

#include <assert.h>
#include <stdio.h>

static int64_t fake_time(void *context)
{
    return *(int64_t *)context;
}

static void test_idle_deadlines(void)
{
    /* AUTH-07: a valid PING refreshes the idle window; the session changes its length. */
    int64_t now = 1000;
    QuizClock clock = {fake_time, &now};
    int64_t last_activity = quiz_now(clock);
    assert(quiz_session_idle_deadline(last_activity, 0) == 61000);
    assert(quiz_session_idle_deadline(last_activity, 42) == 121000);

    now += 30000;
    last_activity = quiz_now(clock);
    now += 119999;
    assert(quiz_now(clock) < quiz_session_idle_deadline(last_activity, 42));
    ++now;
    assert(quiz_now(clock) == quiz_session_idle_deadline(last_activity, 42));

    last_activity = quiz_now(clock);
    now += 60000;
    assert(quiz_now(clock) == quiz_session_idle_deadline(last_activity, 0));
}

static void test_ownership(void)
{
    /* ACL-01: a guest never matches an owner ID, even before a resource has an owner. */
    assert(!quiz_user_owns_resource(0, 0));
    assert(!quiz_user_owns_resource(0, 42));
    assert(!quiz_user_owns_resource(41, 42));
    assert(quiz_user_owns_resource(42, 42));
}

int main(void)
{
    test_idle_deadlines();
    test_ownership();
    puts("Session deadline and ownership unit tests passed");
    return 0;
}
