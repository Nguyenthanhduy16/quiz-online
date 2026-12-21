// Điểm vào của server: đọc tham số, nạp câu hỏi và dữ liệu, tạo socket lắng nghe rồi chạy vòng poll.
// Chạy: ./bin/quiz_server [--host IPv4] [--port PORT] [--data DIR] [--questions FILE] [--log PATH]
#include "quiz/log.h"
#include "quiz/questions.h"
#include "quiz/server.h"
#include "quiz/storage.h"

#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stopping = 0;

static void handle_stop_signal(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void usage(FILE *stream, const char *program)
{
    fprintf(stream, "Usage: %s [--host IPv4] [--port PORT] [--data DIR] [--questions FILE]"
                    " [--log PATH]\n", program);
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
    const char *data_dir = "runtime";
    const char *questions_path = "data/questions.sample.txt";
    const char *log_path = NULL;   // mặc định <data>/server.log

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
        } else if (strcmp(argv[i], "--data") == 0) {
            data_dir = argv[i + 1];
        } else if (strcmp(argv[i], "--questions") == 0) {
            questions_path = argv[i + 1];
        } else if (strcmp(argv[i], "--log") == 0) {
            log_path = argv[i + 1];
        } else {
            usage(stderr, argv[0]);
            return 1;
        }
    }

    umask(0077);   // file dữ liệu và log chỉ tài khoản chạy server đọc được
    if (mkdir(data_dir, 0700) < 0 && errno != EEXIST) {
        perror("Create data directory");
        return 1;
    }
    char default_log[512];
    if (log_path == NULL) {
        snprintf(default_log, sizeof(default_log), "%s/server.log", data_dir);
        log_path = default_log;
    }
    if (log_open(log_path) != 0) {
        perror("Open log");
        return 1;
    }

    static server_t server;   // static: các mảng dữ liệu khá lớn, không đặt trên stack
    server_init(&server);
    server.data_dir = data_dir;
    srand((unsigned)time(NULL));   // chọn câu hỏi ngẫu nhiên bằng rand()

    char error[256];
    if (load_question_file(questions_path, &server.questions, &server.question_count,
                           error, sizeof(error)) != 0) {
        fprintf(stderr, "Load questions %s: %s\n", questions_path, error);
        log_close();
        return 1;
    }

    // Bài đang làm dở lúc server dừng không còn deadline nên bị hủy (ABORTED).
    int aborted = 0;
    if (storage_load(&server, &aborted) != 0) {
        fprintf(stderr, "Load data from %s failed\n", data_dir);
        log_write("WARN", "STORAGE_ERROR", "stage=LOAD");
        free(server.questions);
        log_close();
        return 1;
    }
    if (aborted > 0) {
        log_write("INFO", "ATTEMPT_ABORTED", "count=%d reason=SERVER_RESTART", aborted);
    }

    signal(SIGPIPE, SIG_IGN);   // send() vào socket đã đóng trả lỗi EPIPE thay vì giết server
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_stop_signal;   // không đặt SA_RESTART để poll() trả EINTR
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    int listener = open_listener(host, port);
    if (listener < 0) {
        free(server.questions);
        log_close();
        return 1;
    }

    log_write("INFO", "SERVER_STARTED", "host=%s port=%d questions=%d", host, port,
              server.question_count);
    printf("Listening on %s:%d\n", host, port);
    fflush(stdout);

    int result = server_run(&server, listener, &stopping);

    close(listener);
    log_write(result == 0 ? "INFO" : "WARN", "SERVER_STOPPED", NULL);
    free(server.questions);
    log_close();
    return result == 0 ? 0 : 1;
}
