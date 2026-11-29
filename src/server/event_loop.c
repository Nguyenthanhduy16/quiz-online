#include "quiz/event_loop.h"
#include "quiz/protocol.h"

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
    GUEST_IDLE_MS = 60000,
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
} Connection;

typedef struct {
    Connection *connection;
    QuizClock monotonic;
    QuizClock realtime;
} Dispatch;

static QuizIO handle_request(void *context, const char *body, size_t size)
{
    Dispatch *dispatch = context;
    Connection *connection = dispatch->connection;
    QuizRequest request;
    QuizRequestStatus status = quiz_request_parse(body, size, &request);
    if (status == QUIZ_REQUEST_FATAL || request.id <= connection->last_request_id) {
        cJSON_Delete(request.message);
        return QUIZ_IO_PROTOCOL;
    }

    int64_t now = quiz_now(dispatch->monotonic);
    connection->last_request_id = request.id;
    const char *error = NULL;
    const char *message = NULL;
    bool close_after = false;
    if (status == QUIZ_REQUEST_UNSUPPORTED) {
        error = "UNSUPPORTED_VERSION";
        message = "Unsupported protocol version.";
        close_after = true;
    } else if (status == QUIZ_REQUEST_INVALID) {
        error = "INVALID_ARGUMENT";
        message = "Invalid request envelope.";
    } else {
        connection->last_activity_ms = now;
        if (strcmp(request.op, "PING") != 0 && strcmp(request.op, "QUIT") != 0) {
            error = "UNKNOWN_OPERATION";
            message = "Unknown operation.";
        } else if (request.data->child != NULL) {
            error = "INVALID_ARGUMENT";
            message = "This operation requires an empty data object.";
        } else {
            close_after = strcmp(request.op, "QUIT") == 0;
        }
    }

    QuizIO result = quiz_send_response(&connection->output, &request, error, message,
                                       quiz_now(dispatch->realtime));
    cJSON_Delete(request.message);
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
    quiz_audit_event(log, "DISCONNECT", connection->id, connection->peer, NULL);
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
    return now - connection->last_activity_ms >= GUEST_IDLE_MS ? "IDLE_TIMEOUT" : NULL;
}

static int64_t next_deadline(const Connection *connection)
{
    if (connection->close_at_ms != 0) {
        return connection->close_at_ms;
    }
    int64_t idle_at = connection->last_activity_ms + GUEST_IDLE_MS;
    int64_t frame_at = quiz_input_deadline(&connection->input);
    return idle_at < frame_at ? idle_at : frame_at;
}

static bool service_connection(Connection *connection, short events, QuizAuditLog *log,
                               QuizClock monotonic, QuizClock realtime)
{
    QuizIO result = QUIZ_IO_READY;
    const char *timeout = expired(connection, quiz_now(monotonic));
    if (timeout != NULL) {
        quiz_audit_event(log, timeout, connection->id, connection->peer, timeout);
        return false;
    }

    if ((events & (POLLERR | POLLNVAL)) != 0) {
        result = QUIZ_IO_ERROR;
    } else if (connection->close_at_ms == 0 &&
               ((events & (POLLIN | POLLHUP)) != 0 || quiz_input_pending(&connection->input))) {
        Dispatch dispatch = {connection, monotonic, realtime};
        result = quiz_input_read(&connection->input, connection->fd,
                                 (events & (POLLIN | POLLHUP)) != 0,
                                 monotonic, handle_request, &dispatch);
    }

    if ((result == QUIZ_IO_READY || result == QUIZ_IO_STOP) && (events & POLLOUT) != 0) {
        result = quiz_output_flush(&connection->output, quiz_socket_send, &connection->fd);
    }
    switch (result) {
    case QUIZ_IO_READY:
    case QUIZ_IO_STOP:
        return (events & POLLHUP) == 0 &&
               (connection->close_at_ms == 0 || connection->output.head != NULL);
    case QUIZ_IO_EOF:
        return false;
    case QUIZ_IO_PROTOCOL:
        quiz_audit_event(log, "PROTOCOL_ERROR", connection->id, connection->peer, "PROTOCOL_ERROR");
        return false;
    case QUIZ_IO_OUTPUT_LIMIT:
        quiz_audit_event(log, "SLOW_CONSUMER", connection->id, connection->peer, "SLOW_CONSUMER");
        return false;
    case QUIZ_IO_NO_MEMORY:
        quiz_audit_event(log, "CONNECTION_ERROR", connection->id, connection->peer, "INTERNAL_ERROR");
        return false;
    case QUIZ_IO_ERROR:
        quiz_audit_event(log, "CONNECTION_ERROR", connection->id, connection->peer, "SOCKET_ERROR");
        return false;
    }
    return false;
}

int quiz_run_server(int listener, QuizAuditLog *log, const volatile sig_atomic_t *stopping,
                    QuizClock monotonic, QuizClock realtime)
{
    Connection *connections[MAX_CONNECTIONS] = {0};
    uint64_t next_id = 0;
    size_t cursor = 0;
    size_t free_hint = 0;
    int result = 0;
    while (!*stopping) {
        struct pollfd fds[MAX_CONNECTIONS + 1] = {{listener, POLLIN, 0}};
        size_t slots[MAX_CONNECTIONS];
        size_t count = 1;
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
            slots[count - 1] = slot;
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

        for (size_t i = 1; i < count && !*stopping; ++i) {
            Connection **slot = &connections[slots[i - 1]];
            if (!service_connection(*slot, fds[i].revents, log, monotonic, realtime)) {
                close_connection(slot, log);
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
