#include "quiz/common.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

void line_buffer_init(line_buffer *buffer, size_t max_line)
{
    buffer->len = 0;
    buffer->max_line = max_line;
    buffer->skipping = 0;
}

int line_buffer_append(line_buffer *buffer, const char *bytes, size_t count)
{
    if (count > sizeof(buffer->data) - buffer->len) {
        return -1;
    }
    memcpy(buffer->data + buffer->len, bytes, count);
    buffer->len += count;
    return 0;
}

// Bỏ count byte đầu bộ đệm, dời phần còn lại lên đầu.
static void drop_front(line_buffer *buffer, size_t count)
{
    memmove(buffer->data, buffer->data + count, buffer->len - count);
    buffer->len -= count;
}

int line_buffer_take(line_buffer *buffer, char *out, size_t out_size)
{
    for (;;) {
        char *newline = memchr(buffer->data, '\n', buffer->len);

        if (buffer->skipping) {
            // Đang bỏ đuôi của một dòng quá dài: bỏ tới hết '\n'.
            if (newline == NULL) {
                buffer->len = 0;
                return 0;
            }
            drop_front(buffer, (size_t)(newline - buffer->data) + 1);
            buffer->skipping = 0;
            continue;
        }

        if (newline == NULL) {
            if (buffer->len >= buffer->max_line) {
                buffer->len = 0;      // dòng quá dài mà chưa thấy '\n'
                buffer->skipping = 1;
                return -1;
            }
            return 0;                 // chưa đủ một dòng, chờ recv lần sau
        }

        size_t line_len = (size_t)(newline - buffer->data);
        if (line_len + 1 > buffer->max_line || line_len + 1 > out_size) {
            drop_front(buffer, line_len + 1);
            return -1;
        }
        memcpy(out, buffer->data, line_len);
        if (line_len > 0 && out[line_len - 1] == '\r') {
            line_len--;
        }
        out[line_len] = '\0';
        drop_front(buffer, (size_t)(newline - buffer->data) + 1);
        return 1;
    }
}

int set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

int send_all(int fd, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t sent = send(fd, data, len, 0);
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        if (sent <= 0) {
            return -1;
        }
        data += sent;
        len -= (size_t)sent;
    }
    return 0;
}

static int64_t clock_ms(clockid_t clock)
{
    struct timespec now;
    clock_gettime(clock, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int64_t now_ms(void)
{
    return clock_ms(CLOCK_MONOTONIC);
}

int64_t wall_ms(void)
{
    return clock_ms(CLOCK_REALTIME);
}
