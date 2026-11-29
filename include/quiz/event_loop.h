#ifndef QUIZ_EVENT_LOOP_H
#define QUIZ_EVENT_LOOP_H

#include "quiz/audit_log.h"
#include "quiz/time_util.h"

#include <signal.h>

int quiz_run_server(int listener, QuizAuditLog *log, const volatile sig_atomic_t *stopping,
                    QuizClock monotonic, QuizClock realtime);

#endif
