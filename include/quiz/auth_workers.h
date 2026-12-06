#ifndef QUIZ_AUTH_WORKERS_H
#define QUIZ_AUTH_WORKERS_H

#include "quiz/protocol.h"
#include "quiz/repository.h"

#include <stdbool.h>
#include <stdint.h>

enum { QUIZ_PASSWORD_ITERATIONS = 600000 };

typedef struct QuizAuthWorkers QuizAuthWorkers;

typedef enum {
    QUIZ_AUTH_OK,
    QUIZ_AUTH_REJECTED,
    QUIZ_AUTH_FAILED
} QuizAuthResult;

typedef struct {
    uint64_t connection_id;
    int request_id;
    int64_t started_ms;
    bool registering;
    char username[QUIZ_USERNAME_MAX + 1];
    char password[QUIZ_PASSWORD_MAX + 1];
    QuizCredentials credentials;
    QuizAuthResult result;
} QuizAuthJob;

QuizAuthWorkers *quiz_auth_workers_create(void);
void quiz_auth_workers_destroy(QuizAuthWorkers *workers);
/* Returns 0, EBUSY, or ENOMEM. Copies the job before returning. */
int quiz_auth_workers_submit(QuizAuthWorkers *workers, const QuizAuthJob *job);
int quiz_auth_workers_fd(const QuizAuthWorkers *workers);
void quiz_auth_workers_drain(const QuizAuthWorkers *workers);
bool quiz_auth_workers_take(QuizAuthWorkers *workers, QuizAuthJob *job);

#endif
