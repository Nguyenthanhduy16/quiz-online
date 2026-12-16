// Điểm vào của server: đọc tham số, mở log và DB, tạo socket lắng nghe rồi chạy vòng poll.
// Chạy: ./bin/quiz_server [--host IPv4] [--port PORT] [--db PATH] [--log PATH]
// Nạp câu hỏi (offline, không listen): ./bin/quiz_server [--db PATH] --import-questions FILE
#include "quiz/db.h"
#include "quiz/log.h"
#include "quiz/questions.h"
#include "quiz/server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static volatile sig_atomic_t stopping = 0;

static void handle_stop_signal(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void usage(FILE *stream, const char *program)
{
    fprintf(stream, "Usage: %s [--host IPv4] [--port PORT] [--db PATH] [--log PATH]\n"
                    "       %s [--db PATH] --import-questions FILE\n", program, program);
}

// Chuyển chuỗi thành cổng 1-65535, trả về 0 nếu sai.
static int parse_port(const char *text)
{
    char *end;
    long value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 1 || value > 65535) {
        return 0;
    }
    return (int)value;
}

// Chế độ --import-questions: kiểm tra cả file trước, rồi ghi một transaction và thoát.
static int import_questions(const char *db_path, const char *file_path)
{
    question_record *questions = NULL;
    int count = 0;
    char error[256];
    if (load_question_file(file_path, &questions, &count, error, sizeof(error)) != 0) {
        fprintf(stderr, "Import %s: %s\n", file_path, error);
        return 1;
    }

    sqlite3 *db = NULL;
    if (db_open(&db, db_path) != DB_OK) {
        free(questions);
        return 1;
    }
    int duplicate_id = 0;
    int result = db_import_questions(db, questions, count, &duplicate_id);
    sqlite3_close(db);
    free(questions);

    if (result == DB_DUPLICATE) {
        fprintf(stderr, "Import %s: id %d already exists in the database, nothing imported\n",
                file_path, duplicate_id);
        return 1;
    }
    if (result != DB_OK) {
        fprintf(stderr, "Import %s: database error, nothing imported\n", file_path);
        return 1;
    }
    printf("Imported %d questions from %s\n", count, file_path);
    return 0;
}

static int open_listener(const char *host, int port)
{
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "--host requires an IPv4 address\n");
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }
    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0 ||
        bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(fd, SOMAXCONN) < 0 ||
        set_nonblocking(fd) < 0) {
        perror("Start listener");
        close(fd);
        return -1;
    }
    return fd;
}

int main(int argc, char *argv[])
{
    const char *host = "127.0.0.1";
    int port = 5500;
    const char *db_path = "runtime/quiz.db";
    const char *log_path = "runtime/server.log";
    const char *import_path = NULL;

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout, argv[0]);
        return 0;
    }
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc) {
            usage(stderr, argv[0]);
            return 1;
        }
        if (strcmp(argv[i], "--host") == 0) {
            host = argv[i + 1];
        } else if (strcmp(argv[i], "--port") == 0 && parse_port(argv[i + 1]) != 0) {
            port = parse_port(argv[i + 1]);
        } else if (strcmp(argv[i], "--db") == 0) {
            db_path = argv[i + 1];
        } else if (strcmp(argv[i], "--log") == 0) {
            log_path = argv[i + 1];
        } else if (strcmp(argv[i], "--import-questions") == 0) {
            import_path = argv[i + 1];
        } else {
            usage(stderr, argv[0]);
            return 1;
        }
    }

    umask(0077);   // DB và log chỉ tài khoản chạy server đọc được
    if ((strncmp(db_path, "runtime/", 8) == 0 || strncmp(log_path, "runtime/", 8) == 0) &&
        mkdir("runtime", 0700) < 0 && errno != EEXIST) {
        perror("Create runtime directory");
        return 1;
    }
    if (import_path != NULL) {
        return import_questions(db_path, import_path);
    }
    if (log_open(log_path) != 0) {
        perror("Open log");
        return 1;
    }

    sqlite3 *db = NULL;
    if (db_open(&db, db_path) != DB_OK) {
        log_write("WARN", "STORAGE_ERROR", NULL);
        log_close();
        return 1;
    }

    // Recovery: deadline của bài luyện tập đang làm chỉ có trong RAM, nên sau
    // restart các bài đó không chấm tiếp được và chuyển sang ABORTED.
    int aborted = 0;
    if (db_abort_active_practice(db, &aborted) != DB_OK) {
        fprintf(stderr, "Recover database %s failed\n", db_path);
        log_write("WARN", "STORAGE_ERROR", "stage=RECOVERY");
        sqlite3_close(db);
        log_close();
        return 1;
    }
    if (aborted > 0) {
        log_write("INFO", "ATTEMPT_ABORTED", "mode=PRACTICE count=%d reason=SERVER_RESTART", aborted);
    }

    signal(SIGPIPE, SIG_IGN);   // send() vào socket đã đóng trả lỗi EPIPE thay vì giết server
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_stop_signal;   // không đặt SA_RESTART để poll() trả EINTR
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    int listener = open_listener(host, port);
    if (listener < 0) {
        sqlite3_close(db);
        log_close();
        return 1;
    }

    static server_t server;   // static: mảng 128 client khá lớn, không đặt trên stack
    server_init(&server, db);
    log_write("INFO", "SERVER_STARTED", "host=%s port=%d", host, port);
    printf("Listening on %s:%d\n", host, port);
    fflush(stdout);

    int result = server_run(&server, listener, &stopping);

    close(listener);
    log_write(result == 0 ? "INFO" : "WARN", "SERVER_STOPPED", NULL);
    sqlite3_close(db);
    log_close();
    return result == 0 ? 0 : 1;
}
