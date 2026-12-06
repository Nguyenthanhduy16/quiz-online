#include "quiz/auth.h"

#include <errno.h>
#include <string.h>

const QuizAuthError quiz_auth_required = {"AUTH_REQUIRED", "Sign in to use this operation."};
const QuizAuthError quiz_auth_pending = {"AUTH_PENDING", "Authentication is still in progress."};
const QuizAuthError quiz_already_authenticated = {"ALREADY_AUTHENTICATED", "Sign out first."};

static const QuizAuthError invalid_argument = {"INVALID_ARGUMENT", "Invalid username or password format."};
static const QuizAuthError invalid_credentials = {"INVALID_CREDENTIALS", "Invalid username or password."};
static const QuizAuthError username_taken = {"USERNAME_TAKEN", "This username is already registered."};
static const QuizAuthError session_exists = {"SESSION_EXISTS", "This account already has an active session."};
static const QuizAuthError server_busy = {"SERVER_BUSY", "Authentication queue is full. Try again."};
static const QuizAuthError storage_busy = {"STORAGE_BUSY", "Storage is busy. Try again."};
static const QuizAuthError storage_error = {"STORAGE_ERROR", "Could not access account storage."};
static const QuizAuthError internal_error = {"INTERNAL_ERROR", "Could not complete authentication."};

QuizOperation quiz_operation(const char *name)
{
    static const struct {
        const char *name;
        QuizOperation operation;
    } operations[] = {
        {"PING", QUIZ_OP_PING}, {"QUIT", QUIZ_OP_QUIT}, {"REGISTER", QUIZ_OP_REGISTER},
        {"LOGIN", QUIZ_OP_LOGIN}, {"LOGOUT", QUIZ_OP_LOGOUT},
        {"ROOM_CREATE", QUIZ_OP_PROTECTED}, {"ROOM_LIST", QUIZ_OP_PROTECTED},
        {"ROOM_GET", QUIZ_OP_PROTECTED}, {"ROOM_JOIN", QUIZ_OP_PROTECTED},
        {"ROOM_LEAVE", QUIZ_OP_PROTECTED}, {"ROOM_START", QUIZ_OP_PROTECTED},
        {"PRACTICE_START", QUIZ_OP_PROTECTED}, {"ATTEMPT_LIST", QUIZ_OP_PROTECTED},
        {"ATTEMPT_GET", QUIZ_OP_PROTECTED}, {"ANSWER_SET", QUIZ_OP_PROTECTED},
        {"ATTEMPT_SUBMIT", QUIZ_OP_PROTECTED}, {"RESULT_GET", QUIZ_OP_PROTECTED},
        {"ROOM_RESULTS", QUIZ_OP_PROTECTED}
    };
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); ++i) {
        if (strcmp(name, operations[i].name) == 0) {
            return operations[i].operation;
        }
    }
    return QUIZ_OP_UNKNOWN;
}

bool quiz_user_owns_resource(int64_t actor_id, int64_t owner_id)
{
    return actor_id > 0 && actor_id == owner_id;
}

int64_t quiz_session_idle_deadline(int64_t last_activity_ms, int64_t user_id)
{
    return last_activity_ms + (user_id == 0 ? 60000 : 120000);
}

static const QuizAuthError *storage_failure(int result)
{
    int primary_code = result & 0xff;
    return primary_code == SQLITE_BUSY || primary_code == SQLITE_LOCKED ? &storage_busy : &storage_error;
}

static bool valid_username(const char *username)
{
    size_t length = strlen(username);
    if (length < 3 || length > QUIZ_USERNAME_MAX) {
        return false;
    }
    return strspn(username, "abcdefghijklmnopqrstuvwxyz0123456789_") == length;
}

const QuizAuthError *quiz_auth_start(QuizAuthWorkers *workers, sqlite3 *database,
                                     const QuizRequest *request, uint64_t connection_id,
                                     int64_t now, bool registering)
{
    const cJSON *username = cJSON_GetObjectItemCaseSensitive(request->data, "username");
    const cJSON *password = cJSON_GetObjectItemCaseSensitive(request->data, "password");
    if (cJSON_GetArraySize(request->data) != 2 || !cJSON_IsString(username) || !cJSON_IsString(password)) {
        return &invalid_argument;
    }
    size_t password_length = strlen(password->valuestring);
    if (!valid_username(username->valuestring) || password_length < 8 || password_length > QUIZ_PASSWORD_MAX) {
        return registering ? &invalid_argument : &invalid_credentials;
    }

    QuizAuthJob job = {
        .connection_id = connection_id,
        .request_id = request->id,
        .started_ms = now,
        .registering = registering,
        .credentials = {.iterations = QUIZ_PASSWORD_ITERATIONS}
    };
    if (!registering) {
        int result = quiz_repository_find_user(database, username->valuestring, &job.credentials);
        if (result != SQLITE_OK && result != SQLITE_NOTFOUND) {
            quiz_wipe(&job, sizeof(job));
            return storage_failure(result);
        }
    }
    strcpy(job.username, username->valuestring);
    memcpy(job.password, password->valuestring, password_length + 1);
    int submitted = quiz_auth_workers_submit(workers, &job);
    quiz_wipe(&job, sizeof(job));
    if (submitted == EBUSY) {
        return &server_busy;
    }
    return submitted == 0 ? NULL : &internal_error;
}

const QuizAuthError *quiz_auth_finish(sqlite3 *database, QuizAuthJob *job, bool online,
                                      int64_t now, cJSON **data)
{
    *data = NULL;
    if (job->result != QUIZ_AUTH_OK) {
        return job->result == QUIZ_AUTH_REJECTED ? &invalid_credentials : &internal_error;
    }
    if (!job->registering && online) {
        return &session_exists;
    }

    cJSON *payload = cJSON_CreateObject();
    cJSON *user = cJSON_AddObjectToObject(payload, "user");
    cJSON *id = cJSON_AddNumberToObject(user, "user_id", (double)job->credentials.user_id);
    if (id == NULL || cJSON_AddStringToObject(user, "username", job->username) == NULL ||
        (!job->registering && cJSON_AddNullToObject(payload, "active_context") == NULL)) {
        cJSON_Delete(payload);
        return &internal_error;
    }

    if (job->registering) {
        int result = quiz_repository_create_user(database, job->username, &job->credentials,
                                                 now, &job->credentials.user_id);
        if (result != SQLITE_OK) {
            cJSON_Delete(payload);
            return result == SQLITE_CONSTRAINT_UNIQUE ? &username_taken : storage_failure(result);
        }
        cJSON_SetNumberValue(id, (double)job->credentials.user_id);
    }
    *data = payload;
    return NULL;
}
