#include "quiz/protocol.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

enum { HEARTBEAT_MS = 30000, RESPONSE_TIMEOUT_MS = 10000, CONNECT_TIMEOUT_MS = 5000 };

static volatile sig_atomic_t interrupted;

typedef struct {
    int fd;
    QuizInput input;
    QuizOutput output;
    int last_id;
    int64_t last_seq;
    int64_t last_request_ms;
    const char *pending_op;
    const char *password_op;
    char username[QUIZ_USERNAME_MAX + 1];
    struct termios saved_terminal;
    bool heartbeat;
    bool interactive;
    bool terminal_input;
    bool echo_hidden;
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

static void interrupt_client(int signal_number)
{
    interrupted = signal_number;
}

static bool set_terminal(const struct termios *mode)
{
    int result;
    do {
        result = tcsetattr(STDIN_FILENO, TCSANOW, mode);
    } while (result == -1 && errno == EINTR);
    return result == 0;
}

static bool restore_echo(Client *client)
{
    if (client->echo_hidden && !set_terminal(&client->saved_terminal)) {
        perror("Restore terminal echo");
        return false;
    }
    client->echo_hidden = false;
    return true;
}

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
        fputs(client->password_op == NULL ? "quiz> " : "Password: ", stdout);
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

static bool send_command(Client *client, const char *op, bool heartbeat, const char *password)
{
    if (client->last_id == QUIZ_REQUEST_ID_MAX) {
        fputs("Request IDs exhausted. Reconnect to continue.\n", stderr);
        return false;
    }
    int id = client->last_id + 1;
    QuizIO result = password == NULL ? quiz_send_request(&client->output, id, op) :
        quiz_send_credentials(&client->output, id, op, client->username, password);
    if (result != QUIZ_IO_READY) {
        fputs("Could not queue request\n", stderr);
        return false;
    }
    client->last_id = id;
    client->pending_op = op;
    client->last_request_ms = quiz_now(quiz_monotonic_clock);
    client->heartbeat = heartbeat;
    return true;
}

static bool begin_credentials(Client *client, const char *op, const char *username)
{
    username += strspn(username, " \t");
    size_t size = strlen(username);
    if (size == 0 || size > QUIZ_USERNAME_MAX || strpbrk(username, " \t") != NULL) {
        fputs("Usage: register <username> or login <username>\n", stderr);
        return true;
    }
    if (client->terminal_input) {
        if (tcgetattr(STDIN_FILENO, &client->saved_terminal) != 0) {
            perror("Read terminal settings");
            return false;
        }
        struct termios hidden = client->saved_terminal;
        hidden.c_lflag = (hidden.c_lflag & ~ECHO) | ECHONL;
        if (!set_terminal(&hidden)) {
            perror("Hide password input");
            return false;
        }
        client->echo_hidden = true;
        if (!client->interactive) {
            fputs("Password: ", stderr);
            fflush(stderr);
        }
    }
    memcpy(client->username, username, size + 1);
    client->password_op = op;
    return true;
}

static bool run_line(Client *client)
{
    client->at_prompt = false;
    client->line[client->line_used] = '\0';
    if (client->password_op != NULL) {
        const char *op = client->password_op;
        client->password_op = NULL;
        if (!restore_echo(client)) {
            return false;
        }
        if (client->discard_line || client->line_used > QUIZ_PASSWORD_MAX) {
            fputs("Invalid or too long password\n", stderr);
            return true;
        }
        return send_command(client, op, false, client->line);
    }
    if (client->discard_line) {
        fputs("Invalid or too long command\n", stderr);
        return true;
    }

    char *command = client->line + strspn(client->line, " \t");
    size_t size = strlen(command);
    while (size != 0 && strchr(" \t\r", command[size - 1]) != NULL) {
        command[--size] = '\0';
    }
    if (strcmp(command, "ping") == 0) {
        return send_command(client, "PING", false, NULL);
    }
    if (strcmp(command, "quit") == 0) {
        return send_command(client, "QUIT", false, NULL);
    }
    if (strcmp(command, "logout") == 0) {
        return send_command(client, "LOGOUT", false, NULL);
    }
    if (strncmp(command, "register", 8) == 0 && strchr(" \t", command[8]) != NULL) {
        return begin_credentials(client, "REGISTER", command + 8);
    }
    if (strncmp(command, "login", 5) == 0 && strchr(" \t", command[5]) != NULL) {
        return begin_credentials(client, "LOGIN", command + 5);
    }
    if (strcmp(command, "help") == 0) {
        puts("Commands: register <username>, login <username>, logout, ping, help, quit");
        fflush(stdout);
    } else if (size != 0) {
        fputs("Unknown command. Type help.\n", stderr);
    }
    return true;
}

static bool consume_stdin(Client *client)
{
    while (client->pending_op == NULL && client->stdin_offset < client->stdin_used) {
        char byte = client->stdin_chunk[client->stdin_offset];
        client->stdin_chunk[client->stdin_offset++] = '\0';
        if (byte == '\n') {
            bool handled = run_line(client);
            quiz_wipe(client->line, client->line_used);
            if (!handled) {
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
        if (client->line_used != 0 || client->discard_line) {
            bool handled = run_line(client);
            quiz_wipe(client->line, client->line_used);
            if (!handled) {
                return false;
            }
        }
        if (client->password_op != NULL) {
            client->password_op = NULL;
            fputs("Missing password\n", stderr);
            if (!restore_echo(client)) {
                return false;
            }
        }
        client->line_used = 0;
        client->discard_line = false;
        if (client->pending_op == NULL) {
            return send_command(client, "QUIT", false, NULL);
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
    while (!client->finished && !interrupted) {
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
            !send_command(client, "PING", true, NULL)) {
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

    struct sigaction action = {.sa_handler = interrupt_client};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 || sigaction(SIGTERM, &action, NULL) != 0 ||
        sigaction(SIGHUP, &action, NULL) != 0 || sigaction(SIGQUIT, &action, NULL) != 0) {
        perror("Install signal handlers");
        close(fd);
        return EXIT_FAILURE;
    }

    bool terminal_input = isatty(STDIN_FILENO);
    Client client = {.fd = fd, .terminal_input = terminal_input,
                     .interactive = terminal_input && isatty(STDOUT_FILENO)};
    bool success = run_client(&client);
    success = restore_echo(&client) && success;
    quiz_wipe(client.line, sizeof(client.line));
    quiz_wipe(client.stdin_chunk, sizeof(client.stdin_chunk));
    quiz_input_clear(&client.input);
    quiz_output_clear(&client.output);
    close(fd);
    return interrupted ? 128 + interrupted : success ? EXIT_SUCCESS : EXIT_FAILURE;
}
