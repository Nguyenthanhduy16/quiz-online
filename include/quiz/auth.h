#ifndef QUIZ_AUTH_H
#define QUIZ_AUTH_H

#include "quiz/auth_workers.h"
#include "quiz/protocol.h"

typedef enum {
    QUIZ_OP_UNKNOWN,
    QUIZ_OP_PING,
    QUIZ_OP_QUIT,
    QUIZ_OP_REGISTER,
    QUIZ_OP_LOGIN,
    QUIZ_OP_LOGOUT,
    QUIZ_OP_PROTECTED
} QuizOperation;

typedef struct {
    const char *code;
    const char *message;
} QuizAuthError;

extern const QuizAuthError quiz_auth_required;
extern const QuizAuthError quiz_auth_pending;
extern const QuizAuthError quiz_already_authenticated;

QuizOperation quiz_operation(const char *name);
bool quiz_user_owns_resource(int64_t actor_id, int64_t owner_id);
int64_t quiz_session_idle_deadline(int64_t last_activity_ms, int64_t user_id);
const QuizAuthError *quiz_auth_start(QuizAuthWorkers *workers, sqlite3 *database,
                                     const QuizRequest *request, uint64_t connection_id,
                                     int64_t now, bool registering);
const QuizAuthError *quiz_auth_finish(sqlite3 *database, QuizAuthJob *job, bool session_exists,
                                      int64_t now, cJSON **data);

#endif
