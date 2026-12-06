#include "quiz/event_loop.h"
#include "quiz/auth.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum {
    MAX_CONNECTIONS = 128,
    ACCEPT_BUDGET = 16,
    POLL_INTERVAL_MS = 100,
    CLOSE_TIMEOUT_MS = 1000
};

typedef struct {
    int fd;
    uint64_t id;
    char peer[INET_ADDRSTRLEN + 6];
    QuizInput input;
    QuizOutput output;
    int64_t last_activity_ms;
    int64_t close_at_ms;
    int last_request_id;
    int64_t user_id;
    int auth_request_id;
    const char *auth_operation;
} Connection;

typedef struct {
    sqlite3 *database;
    QuizAuthWorkers *workers;
    QuizAuditLog *log;
    QuizClock monotonic;
    QuizClock realtime;
} Server;

typedef struct {
    Connection *connection;
    const Server *server;
} Dispatch;

static const QuizAuthError unsupported_version = {"UNSUPPORTED_VERSION", "Unsupported protocol version."};
static const QuizAuthError invalid_envelope = {"INVALID_ARGUMENT", "Invalid request envelope."};
static const QuizAuthError unknown_operation = {"UNKNOWN_OPERATION", "Unknown operation."};
static const QuizAuthError expected_empty_data = {"INVALID_ARGUMENT", "This operation requires an empty data object."};
static const QuizAuthError logout_failed = {"INTERNAL_ERROR", "Could not complete logout."};

static void audit_auth(QuizAuditLog *log, const Connection *connection, const QuizRequest *request,
                       int64_t user_id, const char *code, int64_t duration_ms)
{
    quiz_audit_request(log, request->op, connection->id, connection->peer, request->id,
                       user_id, code, duration_ms);
    if (code != NULL && strcmp(code, "SERVER_BUSY") == 0) {
        quiz_audit_request(log, "AUTH_QUEUE_FULL", connection->id, connection->peer, request->id,
                           user_id, code, duration_ms);
    } else if (code != NULL && (strcmp(code, "STORAGE_ERROR") == 0 || strcmp(code, "STORAGE_BUSY") == 0)) {
        quiz_audit_request(log, "STORAGE_ERROR", connection->id, connection->peer, request->id,
                           user_id, code, duration_ms);
    }
}

static QuizIO handle_request(void *context, const char *body, size_t size)
{
    Dispatch *dispatch = context;
    Connection *connection = dispatch->connection;
    const Server *server = dispatch->server;
    QuizRequest request;
    QuizRequestStatus status = quiz_request_parse(body, size, &request);
    if (status == QUIZ_REQUEST_FATAL || request.id <= connection->last_request_id) {
        quiz_request_clear(&request);
        return QUIZ_IO_PROTOCOL;
    }

    int64_t now = quiz_now(server->monotonic);
    connection->last_request_id = request.id;
    const QuizAuthError *error = NULL;
    cJSON *data = NULL;
    bool close_after = false;
    if (status == QUIZ_REQUEST_UNSUPPORTED) {
        error = &unsupported_version;
        close_after = true;
    } else if (status == QUIZ_REQUEST_INVALID) {
        error = &invalid_envelope;
    } else {
        connection->last_activity_ms = now;
        QuizOperation op = quiz_operation(request.op);
        int64_t actor_id = connection->user_id;
        if (connection->auth_request_id != 0 && op != QUIZ_OP_PING && op != QUIZ_OP_QUIT) {
            error = &quiz_auth_pending;
        } else if ((op == QUIZ_OP_LOGOUT || op == QUIZ_OP_PROTECTED) && actor_id == 0) {
            error = &quiz_auth_required;
            quiz_audit_request(server->log, "PERMISSION_DENIED", connection->id, connection->peer,
                               request.id, actor_id, error->code, 0);
        } else if (op == QUIZ_OP_REGISTER || op == QUIZ_OP_LOGIN) {
            error = actor_id != 0 ? &quiz_already_authenticated :
                quiz_auth_start(server->workers, server->database, &request, connection->id,
                                now, op == QUIZ_OP_REGISTER);
            if (error == NULL) {
                connection->auth_request_id = request.id;
                connection->auth_operation = op == QUIZ_OP_REGISTER ? "REGISTER" : "LOGIN";
                quiz_request_clear(&request);
                return QUIZ_IO_READY;
            }
        } else if (op == QUIZ_OP_UNKNOWN || op == QUIZ_OP_PROTECTED) {
            error = &unknown_operation;
        } else if (request.data->child != NULL) {
            error = &expected_empty_data;
        } else if (op == QUIZ_OP_LOGOUT) {
            data = cJSON_CreateObject();
            if (cJSON_AddBoolToObject(data, "logged_out", true) == NULL) {
                cJSON_Delete(data);
                data = NULL;
                error = &logout_failed;
            } else {
                connection->user_id = 0;
            }
        } else {
            close_after = op == QUIZ_OP_QUIT;
        }
        if (op == QUIZ_OP_REGISTER || op == QUIZ_OP_LOGIN || op == QUIZ_OP_LOGOUT) {
            audit_auth(server->log, connection, &request, actor_id, error == NULL ? NULL : error->code,
                       quiz_now(server->monotonic) - now);
        }
    }

    QuizIO result = quiz_send_response(&connection->output, &request,
                                       error == NULL ? NULL : error->code,
                                       error == NULL ? NULL : error->message,
                                       quiz_now(server->realtime), data);
    quiz_request_clear(&request);
    if (result == QUIZ_IO_READY && close_after) {
        connection->close_at_ms = now + CLOSE_TIMEOUT_MS;
        return QUIZ_IO_STOP;
    }
    return result;
}

static void close_connection(Connection **slot, QuizAuditLog *log)
{
    Connection *connection = *slot;
    close(connection->fd);
    quiz_input_clear(&connection->input);
    quiz_output_clear(&connection->output);
    if (connection->auth_request_id != 0) {
        quiz_audit_request(log, connection->auth_operation, connection->id, connection->peer,
                           connection->auth_request_id, 0, "CONNECTION_CLOSED", -1);
    }
    quiz_audit_request(log, "DISCONNECT", connection->id, connection->peer, 0,
                       connection->user_id, NULL, -1);
    free(connection);
    *slot = NULL;
}

static void accept_connections(int listener, Connection **connections, size_t *free_hint,
                               uint64_t *next_id, QuizAuditLog *log, QuizClock clock)
{
    struct sockaddr_in address;
    for (size_t accepted = 0; accepted < ACCEPT_BUDGET; ++accepted) {
        socklen_t length = sizeof(address);
        int fd = accept(listener, (struct sockaddr *)&address, &length);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                quiz_audit_event(log, "ACCEPT_ERROR", 0, NULL, "SOCKET_ERROR");
            }
            return;
        }

        size_t index = *free_hint;
        size_t checked = 0;
        while (checked < MAX_CONNECTIONS && connections[index] != NULL) {
            index = (index + 1) % MAX_CONNECTIONS;
            ++checked;
        }
        if (checked == MAX_CONNECTIONS) {
            quiz_audit_event(log, "CONNECT_REJECTED", 0, NULL, "LIMIT_EXCEEDED");
            close(fd);
            continue;
        }
        if (quiz_set_nonblocking(fd) != 0) {
            quiz_audit_event(log, "CONNECT_REJECTED", 0, NULL, "SOCKET_ERROR");
            close(fd);
            continue;
        }

        Connection *connection = calloc(1, sizeof(*connection));
        if (connection == NULL) {
            quiz_audit_event(log, "CONNECT_REJECTED", 0, NULL, "INTERNAL_ERROR");
            close(fd);
            continue;
        }
        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
        snprintf(connection->peer, sizeof(connection->peer), "%s:%u", ip,
                 (unsigned)ntohs(address.sin_port));
        connection->fd = fd;
        connection->id = ++*next_id;
        connection->last_activity_ms = quiz_now(clock);
        connections[index] = connection;
        *free_hint = (index + 1) % MAX_CONNECTIONS;
        quiz_audit_event(log, "CONNECT", connection->id, connection->peer, NULL);
    }
}

static const char *expired(Connection *connection, int64_t now)
{
    if (connection->close_at_ms != 0) {
        return now >= connection->close_at_ms ? "CLOSE_TIMEOUT" : NULL;
    }
    if (quiz_input_expired(&connection->input, now)) {
        return "FRAME_TIMEOUT";
    }
    return now >= quiz_session_idle_deadline(connection->last_activity_ms, connection->user_id) ?
        "IDLE_TIMEOUT" : NULL;
}

static int64_t next_deadline(const Connection *connection)
{
    if (connection->close_at_ms != 0) {
        return connection->close_at_ms;
    }
    int64_t idle_at = quiz_session_idle_deadline(connection->last_activity_ms, connection->user_id);
    int64_t frame_at = quiz_input_deadline(&connection->input);
    return idle_at < frame_at ? idle_at : frame_at;
}

static bool report_io_result(QuizIO result, Connection *connection, QuizAuditLog *log)
{
    const char *event;
    const char *code;
    switch (result) {
    case QUIZ_IO_READY:
    case QUIZ_IO_STOP:
        return true;
    case QUIZ_IO_EOF:
        return false;
    case QUIZ_IO_PROTOCOL:
        event = "PROTOCOL_ERROR";
        code = "PROTOCOL_ERROR";
        break;
    case QUIZ_IO_OUTPUT_LIMIT:
        event = "SLOW_CONSUMER";
        code = "SLOW_CONSUMER";
        break;
    case QUIZ_IO_NO_MEMORY:
        event = "CONNECTION_ERROR";
        code = "INTERNAL_ERROR";
        break;
    default:
        event = "CONNECTION_ERROR";
        code = "SOCKET_ERROR";
        break;
    }
    quiz_audit_request(log, event, connection->id, connection->peer, 0, connection->user_id, code, -1);
    return false;
}

static bool service_connection(Connection *connection, short events, const Server *server)
{
    QuizIO result = QUIZ_IO_READY;
    const char *timeout = expired(connection, quiz_now(server->monotonic));
    if (timeout != NULL) {
        quiz_audit_request(server->log, timeout, connection->id, connection->peer, 0,
                           connection->user_id, timeout, -1);
        return false;
    }

    if ((events & (POLLERR | POLLNVAL)) != 0) {
        result = QUIZ_IO_ERROR;
    } else if (connection->close_at_ms == 0 &&
               ((events & (POLLIN | POLLHUP)) != 0 || quiz_input_pending(&connection->input))) {
        Dispatch dispatch = {connection, server};
        result = quiz_input_read(&connection->input, connection->fd,
                                 (events & (POLLIN | POLLHUP)) != 0,
                                 server->monotonic, handle_request, &dispatch);
    }

    if ((result == QUIZ_IO_READY || result == QUIZ_IO_STOP) && (events & POLLOUT) != 0) {
        result = quiz_output_flush(&connection->output, quiz_socket_send, &connection->fd);
    }
    return report_io_result(result, connection, server->log) && (events & POLLHUP) == 0 &&
           (connection->close_at_ms == 0 || connection->output.head != NULL);
}

static void finish_auth(const Server *server, Connection **connections, QuizAuthJob *job)
{
    Connection **slot = NULL;
    bool online = false;
    for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
        Connection *connection = connections[i];
        if (connection != NULL) {
            if (connection->id == job->connection_id) {
                slot = &connections[i];
            }
            if (quiz_user_owns_resource(connection->user_id, job->credentials.user_id)) {
                online = true;
            }
        }
    }
    if (slot == NULL || (*slot)->auth_request_id != job->request_id || (*slot)->close_at_ms != 0) {
        return;
    }

    Connection *connection = *slot;
    QuizRequest request = {.id = job->request_id, .op = connection->auth_operation};
    connection->auth_request_id = 0;
    connection->auth_operation = NULL;
    int64_t wall_now = quiz_now(server->realtime);
    cJSON *data;
    const QuizAuthError *error = quiz_auth_finish(server->database, job, online, wall_now, &data);
    int64_t user_id = error == NULL ? job->credentials.user_id : 0;
    if (error == NULL && !job->registering) {
        connection->user_id = user_id;
    }
    audit_auth(server->log, connection, &request, user_id, error == NULL ? NULL : error->code,
               quiz_now(server->monotonic) - job->started_ms);
    QuizIO result = quiz_send_response(&connection->output, &request,
                                       error == NULL ? NULL : error->code,
                                       error == NULL ? NULL : error->message, wall_now, data);
    if (!report_io_result(result, connection, server->log)) {
        close_connection(slot, server->log);
    }
}

int quiz_run_server(int listener, sqlite3 *database, QuizAuthWorkers *workers, QuizAuditLog *log,
                    const volatile sig_atomic_t *stopping, QuizClock monotonic, QuizClock realtime)
{
    const Server server = {database, workers, log, monotonic, realtime};
    Connection *connections[MAX_CONNECTIONS] = {0};
    uint64_t next_id = 0;
    size_t cursor = 0;
    size_t free_hint = 0;
    int result = 0;
    while (!*stopping) {
        struct pollfd fds[MAX_CONNECTIONS + 2] = {
            {listener, POLLIN, 0}, {quiz_auth_workers_fd(workers), POLLIN, 0}
        };
        size_t slots[MAX_CONNECTIONS];
        size_t count = 2;
        int timeout = POLL_INTERVAL_MS;
        int64_t now = quiz_now(monotonic);
        for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
            size_t slot = (cursor + i) % MAX_CONNECTIONS;
            Connection *connection = connections[slot];
            if (connection == NULL) {
                continue;
            }
            short events = 0;
            if (connection->close_at_ms == 0) {
                events = POLLIN;
                if (quiz_input_pending(&connection->input)) {
                    timeout = 0;
                }
            }
            if (connection->output.head != NULL) {
                events |= POLLOUT;
            }
            int64_t remaining = next_deadline(connection) - now;
            if (remaining < timeout) {
                timeout = remaining <= 0 ? 0 : (int)remaining;
            }
            fds[count] = (struct pollfd){connection->fd, events, 0};
            slots[count - 2] = slot;
            ++count;
        }

        int ready = poll(fds, count, timeout);
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (*stopping) {
            break;
        }
        if (ready < 0 || (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            quiz_audit_event(log, "LISTENER_ERROR", 0, NULL, "SOCKET_ERROR");
            result = -1;
            break;
        }
        if ((fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            quiz_audit_event(log, "AUTH_WORKER_ERROR", 0, NULL, "INTERNAL_ERROR");
            result = -1;
            break;
        }

        for (size_t i = 2; i < count && !*stopping; ++i) {
            Connection **slot = &connections[slots[i - 2]];
            if (!service_connection(*slot, fds[i].revents, &server)) {
                close_connection(slot, log);
            }
        }
        if (!*stopping && (fds[1].revents & POLLIN) != 0) {
            quiz_auth_workers_drain(workers);
            QuizAuthJob job;
            while (!*stopping && quiz_auth_workers_take(workers, &job)) {
                finish_auth(&server, connections, &job);
                quiz_wipe(&job, sizeof(job));
            }
        }
        if (!*stopping && (fds[0].revents & POLLIN) != 0) {
            accept_connections(listener, connections, &free_hint, &next_id, log, monotonic);
        }
        cursor = (cursor + 1) % MAX_CONNECTIONS;
    }
    for (size_t i = 0; i < MAX_CONNECTIONS; ++i) {
        if (connections[i] != NULL) {
            close_connection(&connections[i], log);
        }
    }
    return result;
}
