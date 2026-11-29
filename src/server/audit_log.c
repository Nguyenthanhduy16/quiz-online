#include "quiz/audit_log.h"
#include "quiz/time_util.h"

#include <cJSON.h>
#include <stdbool.h>

void quiz_audit_event(QuizAuditLog *log, const char *event, uint64_t connection_id,
                      const char *peer, const char *error_code)
{
    if (log->file == NULL) {
        if (quiz_now(quiz_monotonic_clock) < log->retry_at_ms) {
            return;
        }
        log->file = fopen(log->path, "a");
        if (log->file == NULL) {
            perror("Reopen audit log");
            log->retry_at_ms = quiz_now(quiz_monotonic_clock) + 5000;
            return;
        }
    }

    cJSON *record = cJSON_CreateObject();
    bool built = record != NULL &&
        cJSON_AddNumberToObject(record, "time_ms", (double)quiz_now(quiz_realtime_clock)) != NULL &&
        cJSON_AddStringToObject(record, "level", error_code == NULL ? "INFO" : "WARN") != NULL &&
        cJSON_AddStringToObject(record, "event", event) != NULL &&
        cJSON_AddStringToObject(record, "outcome", error_code == NULL ? "SUCCESS" : "ERROR") != NULL &&
        (connection_id == 0 || cJSON_AddNumberToObject(record, "connection_id",
                                                       (double)connection_id) != NULL) &&
        (peer == NULL || cJSON_AddStringToObject(record, "peer", peer) != NULL) &&
        (error_code == NULL || cJSON_AddStringToObject(record, "error_code", error_code) != NULL);
    char *line = built ? cJSON_PrintUnformatted(record) : NULL;
    cJSON_Delete(record);
    if (line == NULL) {
        fputs("Could not format audit log entry\n", stderr);
        return;
    }
    if (fprintf(log->file, "%s\n", line) < 0 || fflush(log->file) == EOF) {
        perror("Write audit log");
        fclose(log->file);
        log->file = NULL;
        log->retry_at_ms = quiz_now(quiz_monotonic_clock) + 5000;
    }
    cJSON_free(line);
}
