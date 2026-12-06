#ifndef QUIZ_PROTOCOL_H
#define QUIZ_PROTOCOL_H

#include "quiz/frame.h"

#include <cJSON.h>
#include <stdint.h>

enum {
    QUIZ_PROTOCOL_VERSION = 1,
    QUIZ_REQUEST_ID_MAX = 2147483647,
    QUIZ_USERNAME_MAX = 32,
    QUIZ_PASSWORD_MAX = 128
};

typedef struct {
    cJSON *message;
    cJSON *data;
    const char *op;
    int id;
} QuizRequest;

typedef enum {
    QUIZ_REQUEST_VALID,
    QUIZ_REQUEST_INVALID,
    QUIZ_REQUEST_UNSUPPORTED,
    QUIZ_REQUEST_FATAL
} QuizRequestStatus;

typedef struct {
    cJSON *message;
    const char *op;
    const char *event;
    int id;
    int64_t seq;
} QuizIncoming;

QuizRequestStatus quiz_request_parse(const char *body, size_t size, QuizRequest *request);
void quiz_request_clear(QuizRequest *request);
bool quiz_incoming_parse(const char *body, size_t size, QuizIncoming *incoming);
QuizIO quiz_send_request(QuizOutput *output, int id, const char *op);
QuizIO quiz_send_credentials(QuizOutput *output, int id, const char *op,
                             const char *username, const char *password);
/* Takes ownership of optional data. */
QuizIO quiz_send_response(QuizOutput *output, const QuizRequest *request,
                          const char *error, const char *message, int64_t server_time_ms,
                          cJSON *data);
bool quiz_parse_port(const char *text, uint16_t *port);

#endif
