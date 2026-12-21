// Client CLI: chỉ chuyển tiếp. Mọi thứ người dùng gõ được gửi nguyên văn lên
// server, mọi thứ server gửi về được in nguyên văn ra màn hình.
// Chạy: ./bin/quiz_client <host> <port>
// Dùng poll() theo dõi cả bàn phím và socket để event (ví dụ hết giờ) hiện ngay
// cả khi người dùng chưa gõ gì.
#include "quiz/common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int connect_server(const char *host, const char *port_text)
{
    char *end;
    long port = strtol(port_text, &end, 10);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    if (end == port_text || *end != '\0' || port < 1 || port > 65535 ||
        inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "Usage: quiz_client <IPv4 host> <port>\n");
        return -1;
    }

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0 || connect(sock, (struct sockaddr *)&address, sizeof(address)) < 0) {
        fprintf(stderr, "Could not connect to %s:%s\n", host, port_text);
        if (sock >= 0) {
            close(sock);
        }
        return -1;
    }
    return sock;
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <IPv4 host> <port>\n", argv[0]);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    int sock = connect_server(argv[1], argv[2]);
    if (sock < 0) {
        return 1;
    }

    int stdin_open = 1;
    char buffer[4096];
    for (;;) {
        struct pollfd fds[2];
        fds[0].fd = sock;
        fds[0].events = POLLIN;
        fds[1].fd = stdin_open ? STDIN_FILENO : -1;   // -1: poll bỏ qua
        fds[1].events = POLLIN;
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("poll");
            break;
        }

        // Server gửi gì thì in nấy. recv trả 0 nghĩa là server đã đóng kết nối.
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t received = recv(sock, buffer, sizeof(buffer), 0);
            if (received <= 0) {
                break;
            }
            fwrite(buffer, 1, (size_t)received, stdout);
            fflush(stdout);
        }

        // Người dùng gõ gì thì gửi nấy. Hết input (Ctrl+D hoặc hết pipe) thì gửi QUIT;
        // "\n" đầu kết thúc dòng cuối nếu nó chưa có '\n'. Sau đó chờ server đóng.
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (count > 0) {
                send_all(sock, buffer, (size_t)count);
            } else {
                stdin_open = 0;
                send_all(sock, "\nQUIT\n", 6);
            }
        }
    }
    close(sock);
    return 0;
}
