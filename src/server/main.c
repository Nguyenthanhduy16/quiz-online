#include "quiz/event_loop.h"
#include "quiz/protocol.h"
#include "quiz/repository.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;

typedef struct {
    const char *host;
    uint16_t port;
    const char *db_path;
    const char *log_path;
} Options;

static void stop_server(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void usage(FILE *stream, const char *program)
{
    fprintf(stream, "Usage: %s [--host IPv4] [--port PORT] [--db PATH] [--log PATH]\n", program);
}

static bool parse_options(int argc, char **argv, Options *options)
{
    *options = (Options){"127.0.0.1", 5500, "runtime/quiz.db", "runtime/server.jsonl"};
    for (int i = 1; i + 1 < argc; i += 2) {
        const char *name = argv[i];
        const char *value = argv[i + 1];
        if (value[0] == '\0') {
            return false;
        }
        if (strcmp(name, "--host") == 0) {
            options->host = value;
        } else if (strcmp(name, "--port") == 0) {
            if (!quiz_parse_port(value, &options->port)) {
                return false;
            }
        } else if (strcmp(name, "--db") == 0) {
            options->db_path = value;
        } else if (strcmp(name, "--log") == 0) {
            options->log_path = value;
        } else {
            return false;
        }
    }
    return argc % 2 != 0;
}

static bool runtime_path(const char *path)
{
    if (strncmp(path, "./", 2) == 0) {
        path += 2;
    }
    return strncmp(path, "runtime/", 8) == 0;
}

static int distinct_log(FILE *log, const char *db_path)
{
    struct stat log_info;
    if (fstat(fileno(log), &log_info) != 0) {
        return -1;
    }

    const char *suffixes[] = {"", "-wal", "-shm", "-journal"};
    char *resolved = realpath(db_path, NULL);
    int result = 1;
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
        char *path = sqlite3_mprintf("%s%s", resolved == NULL ? db_path : resolved, suffixes[i]);
        if (path == NULL) {
            errno = ENOMEM;
            result = -1;
            break;
        }
        struct stat db_info;
        bool same_file = stat(path, &db_info) == 0 && log_info.st_dev == db_info.st_dev &&
                         log_info.st_ino == db_info.st_ino;
        sqlite3_free(path);
        if (same_file) {
            result = 0;
            break;
        }
    }
    free(resolved);
    return result;
}

static int open_listener(struct sockaddr_in address)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    int retain = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &retain, sizeof(retain)) != 0 ||
        quiz_set_nonblocking(fd) != 0 ||
        bind(fd, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(fd, SOMAXCONN) != 0) {
        int saved_errno = errno;
        close(fd);
        errno = saved_errno;
        return -1;
    }
    return fd;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout, argv[0]);
        return EXIT_SUCCESS;
    }
    Options options;
    if (!parse_options(argc, argv, &options)) {
        usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(options.port)};
    if (inet_pton(AF_INET, options.host, &address.sin_addr) != 1) {
        fputs("--host requires an IPv4 address\n", stderr);
        return EXIT_FAILURE;
    }

    umask(0077);
    if ((runtime_path(options.db_path) || runtime_path(options.log_path)) &&
        mkdir("runtime", 0700) != 0 && errno != EEXIST) {
        perror("Create runtime directory");
        return EXIT_FAILURE;
    }
    QuizAuditLog log = {.file = fopen(options.log_path, "a"), .path = options.log_path};
    if (log.file == NULL) {
        perror("Open audit log");
        return EXIT_FAILURE;
    }
    int distinct = distinct_log(log.file, options.db_path);
    if (distinct != 1) {
        if (distinct == 0) {
            fputs("Audit log must be separate from the SQLite files\n", stderr);
        } else {
            perror("Check audit log path");
        }
        fclose(log.file);
        return EXIT_FAILURE;
    }

    int exit_code = EXIT_FAILURE;
    sqlite3 *database = NULL;
    QuizAuthWorkers *workers = NULL;
    char *error = NULL;
    struct sigaction action = {.sa_handler = stop_server};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 || sigaction(SIGTERM, &action, NULL) != 0) {
        perror("Install signal handlers");
    } else if (quiz_repository_open(&database, options.db_path, &error) != SQLITE_OK) {
        fprintf(stderr, "Open SQLite repository: %s\n", error == NULL ? "SQLite error" : error);
        quiz_audit_event(&log, "STORAGE_ERROR", 0, NULL, "STORAGE_ERROR");
    } else if ((workers = quiz_auth_workers_create()) == NULL) {
        perror("Start authentication workers");
        quiz_audit_event(&log, "AUTH_WORKER_ERROR", 0, NULL, "INTERNAL_ERROR");
    } else {
        int listener = open_listener(address);
        if (listener < 0) {
            perror("Start listener");
            quiz_audit_event(&log, "LISTENER_ERROR", 0, NULL, "SOCKET_ERROR");
        } else {
            quiz_audit_event(&log, "SERVER_STARTED", 0, NULL, NULL);
            printf("Listening on %s:%u\n", options.host, (unsigned)options.port);
            fflush(stdout);

            int result = quiz_run_server(listener, database, workers, &log, &stopping,
                                         quiz_monotonic_clock, quiz_realtime_clock);
            close(listener);
            quiz_audit_event(&log, "SERVER_STOPPED", 0, NULL, result == 0 ? NULL : "INTERNAL_ERROR");
            exit_code = result == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }
    if (workers != NULL) {
        quiz_auth_workers_destroy(workers);
    }
    sqlite3_free(error);
    sqlite3_close(database);
    if (log.file != NULL) {
        fclose(log.file);
    }
    return exit_code;
}
