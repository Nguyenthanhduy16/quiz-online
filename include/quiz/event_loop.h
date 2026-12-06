#ifndef QUIZ_EVENT_LOOP_H
#define QUIZ_EVENT_LOOP_H

#include "quiz/audit_log.h"
#include "quiz/auth_workers.h"
#include "quiz/time_util.h"

#include <signal.h>

int quiz_run_server(int listener, sqlite3 *database, QuizAuthWorkers *workers, QuizAuditLog *log,
                    const volatile sig_atomic_t *stopping, QuizClock monotonic, QuizClock realtime);

#endif
