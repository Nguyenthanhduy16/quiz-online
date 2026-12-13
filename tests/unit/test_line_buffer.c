// Unit test cho line_buffer: tách dòng khi TCP chia nhỏ hoặc gộp dữ liệu (NET-01..03).
#include "quiz/common.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                            \
            failures++;                                                     \
        }                                                                   \
    } while (0)

static void test_line_split_byte_by_byte(void)
{
    // NET-01: gửi từng byte, kể cả cắt giữa ký tự UTF-8 "ữ" (3 byte).
    const char *message = "LOGIN tr\xe1\xbb\xafng 12345678\r\n";
    line_buffer buffer;
    line_buffer_init(&buffer, REQUEST_LINE_MAX);
    char line[REQUEST_LINE_MAX];
    size_t len = strlen(message);
    for (size_t i = 0; i + 1 < len; i++) {
        CHECK(line_buffer_append(&buffer, message + i, 1) == 0);
        CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 0);   // chưa có '\n'
    }
    CHECK(line_buffer_append(&buffer, message + len - 1, 1) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "LOGIN tr\xe1\xbb\xafng 12345678") == 0);   // đã bỏ "\r\n"
    CHECK(buffer.len == 0);
}

static void test_coalesced_lines_keep_order(void)
{
    // NET-02: ba dòng trong một lần nhận, dòng thứ ba chưa có '\n'.
    line_buffer buffer;
    line_buffer_init(&buffer, REQUEST_LINE_MAX);
    char line[REQUEST_LINE_MAX];
    const char *chunk = "PING\nLOGIN a b\nLOG";
    CHECK(line_buffer_append(&buffer, chunk, strlen(chunk)) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "PING") == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "LOGIN a b") == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 0);
    CHECK(line_buffer_append(&buffer, "OUT\n", 4) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "LOGOUT") == 0);
}

static void test_empty_line(void)
{
    line_buffer buffer;
    line_buffer_init(&buffer, REQUEST_LINE_MAX);
    char line[REQUEST_LINE_MAX];
    CHECK(line_buffer_append(&buffer, "\n", 1) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(line[0] == '\0');
}

static void test_too_long_line(void)
{
    // NET-03: dòng dài hơn giới hạn bị từ chối, dòng sau vẫn đọc được.
    line_buffer buffer;
    line_buffer_init(&buffer, 8);   // tối đa 7 ký tự + '\n'
    char line[8];

    CHECK(line_buffer_append(&buffer, "1234567\n", 8) == 0);       // đúng biên
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "1234567") == 0);

    CHECK(line_buffer_append(&buffer, "12345678\nPING\n", 14) == 0);   // quá 1 byte
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == -1);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "PING") == 0);

    // Dòng quá dài và chưa có '\n': bỏ cả phần đến sau.
    CHECK(line_buffer_append(&buffer, "AAAAAAAA", 8) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == -1);
    CHECK(line_buffer_append(&buffer, "AAA\nQUIT\n", 9) == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 1);
    CHECK(strcmp(line, "QUIT") == 0);
    CHECK(line_buffer_take(&buffer, line, sizeof(line)) == 0);
}

static void test_append_rejects_overflow(void)
{
    line_buffer buffer;
    line_buffer_init(&buffer, REQUEST_LINE_MAX);
    char big[sizeof(buffer.data) + 1];
    memset(big, 'x', sizeof(big));
    CHECK(line_buffer_append(&buffer, big, sizeof(buffer.data)) == 0);
    CHECK(line_buffer_append(&buffer, big, 1) == -1);
}

int main(void)
{
    test_line_split_byte_by_byte();
    test_coalesced_lines_keep_order();
    test_empty_line();
    test_too_long_line();
    test_append_rejects_overflow();
    if (failures == 0) {
        printf("test_line_buffer: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
