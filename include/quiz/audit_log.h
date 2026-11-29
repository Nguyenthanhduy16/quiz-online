#ifndef QUIZ_AUDIT_LOG_H
#define QUIZ_AUDIT_LOG_H

#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    const char *path;
    int64_t retry_at_ms;
} QuizAuditLog;

void quiz_audit_event(QuizAuditLog *log, const char *event, uint64_t connection_id,
                      const char *peer, const char *error_code);

#endif
