#include "quiz/protocol.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum { HEARTBEAT_MS = 30000, RESPONSE_TIMEOUT_MS = 10000, CONNECT_TIMEOUT_MS = 5000 };

typedef struct {
    int fd;
    QuizInput input;
    QuizOutput output;
    int last_id;
    int64_t last_seq;
    int64_t last_request_ms;
    const char *pending_op;
    bool heartbeat;
    bool interactive;
    bool at_prompt;
    bool finished;
    bool failed;
    bool stdin_eof;
    bool discard_line;
    char line[512];
    size_t line_used;
    char stdin_chunk[4096];
    size_t stdin_used;
    size_t stdin_offset;
} Client;

static int connect_server(const char *host, const char *port)
{
    struct addrinfo hint = {
        .ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_flags = AI_NUMERICSERV
    };
    struct addrinfo *addresses;
    int result = getaddrinfo(host, port, &hint, &addresses);
    if (result != 0) {
        fprintf(stderr, "Resolve %s: %s\n", host, gai_strerror(result));
        return -1;
    }

    int fd = -1;
    for (const struct addrinfo *address = addresses; address != NULL; address = address->ai_next) {
        fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (quiz_set_nonblocking(fd) == 0) {
            if (connect(fd, address->ai_addr, address->ai_addrlen) == 0) {
                break;
            }
            if (errno == EINPROGRESS) {
                struct pollfd poll_fd = {fd, POLLOUT, 0};
                int error = 0;
                socklen_t size = sizeof(error);
                if (poll(&poll_fd, 1, CONNECT_TIMEOUT_MS) > 0 &&
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0) {
                    break;
                }
            }
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(addresses);
    if (fd < 0) {
        fprintf(stderr, "Could not connect to %s:%s\n", host, port);
    }
    return fd;
}

static void show_prompt(Client *client)
{
    if (client->interactive && !client->stdin_eof && !client->at_prompt &&
        client->pending_op == NULL) {
        fputs("quiz> ", stdout);
        fflush(stdout);
        client->at_prompt = true;
    }
}

static void show_message(Client *client, const char *kind, const cJSON *message)
{
    char *json = cJSON_PrintUnformatted(message);
    if (json == NULL) {
        fputs("Could not format server message\n", stderr);
        return;
    }
    if (client->at_prompt) {
        fputc('\n', stdout);
        client->at_prompt = false;
    }
    printf("%s %s\n", kind, json);
    fflush(stdout);
    cJSON_free(json);
}

static QuizIO handle_frame(void *context, const char *body, size_t size)
{
    Client *client = context;
    QuizIncoming incoming;
    bool valid = quiz_incoming_parse(body, size, &incoming);
    QuizIO result = QUIZ_IO_PROTOCOL;
    if (valid && incoming.event != NULL && incoming.seq == client->last_seq + 1) {
        client->last_seq = incoming.seq;
        show_message(client, "EVENT", incoming.message);
        result = QUIZ_IO_READY;
    } else if (valid && incoming.op != NULL && client->pending_op != NULL &&
               incoming.id == client->last_id && strcmp(incoming.op, client->pending_op) == 0) {
        bool ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(incoming.message, "ok"));
        if (!client->heartbeat || !ok) {
            show_message(client, "RESPONSE", incoming.message);
        }
        if (strcmp(client->pending_op, "QUIT") == 0) {
            client->finished = true;
            client->failed = !ok;
        }
        client->pending_op = NULL;
        result = client->finished ? QUIZ_IO_STOP : QUIZ_IO_READY;
    }
    cJSON_Delete(incoming.message);
    return result;
}

static bool send_command(Client *client, const char *op, bool heartbeat)
{
    if (client->last_id == QUIZ_REQUEST_ID_MAX) {
        fputs("Request IDs exhausted. Reconnect to continue.\n", stderr);
        return false;
    }
    int id = client->last_id + 1;
    if (quiz_send_request(&client->output, id, op) != QUIZ_IO_READY) {
        fputs("Could not queue request\n", stderr);
        return false;
    }
    client->last_id = id;
    client->pending_op = op;
    client->last_request_ms = quiz_now(quiz_monotonic_clock);
    client->heartbeat = heartbeat;
    return true;
}

static bool run_line(Client *client)
{
    client->at_prompt = false;
    if (client->discard_line) {
        fputs("Invalid or too long command\n", stderr);
        return true;
    }

    client->line[client->line_used] = '\0';
    char *command = client->line + strspn(client->line, " \t");
    size_t size = strlen(command);
    while (size != 0 && strchr(" \t\r", command[size - 1]) != NULL) {
        command[--size] = '\0';
    }
    if (strcmp(command, "ping") == 0) {
        return send_command(client, "PING", false);
    }
    if (strcmp(command, "quit") == 0) {
        return send_command(client, "QUIT", false);
    }
    if (strcmp(command, "help") == 0) {
        puts("Commands: ping, help, quit");
        fflush(stdout);
    } else if (size != 0) {
        fputs("Unknown command. Type help.\n", stderr);
    }
    return true;
}

static bool consume_stdin(Client *client)
{
    while (client->pending_op == NULL && client->stdin_offset < client->stdin_used) {
        char byte = client->stdin_chunk[client->stdin_offset++];
        if (byte == '\n') {
            if (!run_line(client)) {
                return false;
            }
            client->line_used = 0;
            client->discard_line = false;
        } else if (byte == '\0' || client->line_used == sizeof(client->line) - 1) {
            client->discard_line = true;
        } else if (!client->discard_line) {
            client->line[client->line_used++] = byte;
        }
    }
    if (client->stdin_eof && client->pending_op == NULL) {
        if ((client->line_used != 0 || client->discard_line) && !run_line(client)) {
            return false;
        }
        client->line_used = 0;
        client->discard_line = false;
        if (client->pending_op == NULL) {
            return send_command(client, "QUIT", false);
        }
    }
    return true;
}

static bool read_stdin(Client *client)
{
    ssize_t received = read(STDIN_FILENO, client->stdin_chunk, sizeof(client->stdin_chunk));
    if (received < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            return true;
        }
        perror("Read command");
        return false;
    }
    client->stdin_used = (size_t)received;
    client->stdin_offset = 0;
    client->stdin_eof = received == 0;
    return true;
}

static bool socket_ready(Client *client, short events)
{
    if ((events & (POLLERR | POLLNVAL)) != 0) {
        fputs("Connection lost\n", stderr);
        return false;
    }
    if ((events & (POLLIN | POLLHUP)) != 0 || quiz_input_pending(&client->input)) {
        QuizIO result = quiz_input_read(&client->input, client->fd,
                                        (events & (POLLIN | POLLHUP)) != 0,
                                        quiz_monotonic_clock, handle_frame, client);
        if (result != QUIZ_IO_READY && result != QUIZ_IO_STOP) {
            fputs(result == QUIZ_IO_PROTOCOL ? "Invalid server message\n" : "Connection lost\n",
                  stderr);
            return false;
        }
    }
    if (!client->finished && (events & POLLOUT) != 0 &&
        quiz_output_flush(&client->output, quiz_socket_send, &client->fd) != QUIZ_IO_READY) {
        fputs("Could not send request\n", stderr);
        return false;
    }
    return true;
}

static bool run_client(Client *client)
{
    client->last_request_ms = quiz_now(quiz_monotonic_clock);
    while (!client->finished) {
        if (!consume_stdin(client)) {
            return false;
        }
        int64_t now = quiz_now(quiz_monotonic_clock);
        int64_t elapsed = now - client->last_request_ms;
        if (quiz_input_expired(&client->input, now) ||
            (client->pending_op != NULL && elapsed >= RESPONSE_TIMEOUT_MS)) {
            fputs("Timed out waiting for server\n", stderr);
            return false;
        }
        if (client->pending_op == NULL && elapsed >= HEARTBEAT_MS &&
            !send_command(client, "PING", true)) {
            return false;
        }
        show_prompt(client);

        struct pollfd fds[2] = {
            {client->fd, POLLIN, 0},
            {client->pending_op == NULL && !client->stdin_eof ? STDIN_FILENO : -1, POLLIN, 0}
        };
        if (client->output.head != NULL) {
            fds[0].events |= POLLOUT;
        }
        int ready = poll(fds, 2, quiz_input_pending(&client->input) ? 0 : 100);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("Poll");
            return false;
        }
        if (!socket_ready(client, fds[0].revents)) {
            return false;
        }
        if ((fds[1].revents & (POLLIN | POLLHUP)) != 0 && !read_stdin(client)) {
            return false;
        }
        if ((fds[1].revents & (POLLERR | POLLNVAL)) != 0) {
            fputs("Could not poll standard input\n", stderr);
            return false;
        }
    }
    return !client->failed;
}

int main(int argc, char **argv)
{
    bool help = argc == 2 && strcmp(argv[1], "--help") == 0;
    uint16_t port;
    if (argc != 3 || !quiz_parse_port(argv[2], &port)) {
        fprintf(help ? stdout : stderr, "Usage: %s HOST PORT\n", argv[0]);
        return help ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    char port_text[6];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    int fd = connect_server(argv[1], port_text);
    if (fd < 0) {
        return EXIT_FAILURE;
    }

    Client client = {.fd = fd, .interactive = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)};
    bool success = run_client(&client);
    quiz_input_clear(&client.input);
    quiz_output_clear(&client.output);
    close(fd);
    return success ? EXIT_SUCCESS : EXIT_FAILURE;
}
