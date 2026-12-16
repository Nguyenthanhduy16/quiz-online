// Unit test cho questions.c: kiểm tra dòng seed, đọc file và chọn đề không lặp (QB-01, QB-02, QB-04).
#include "quiz/questions.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                            \
            failures++;                                                     \
        }                                                                   \
    } while (0)

// Gọi parse_question_line trên một bản sao (hàm sửa chuỗi đầu vào).
static int parse(const char *text, question_record *question, const char **error)
{
    static char line[8192];
    snprintf(line, sizeof(line), "%s", text);
    *error = NULL;
    return parse_question_line(line, question, error);
}

static int parses(const char *text)
{
    question_record question;
    const char *error;
    return parse(text, &question, &error);
}

// Dòng với nội dung câu hỏi và lựa chọn A có độ dài cho trước.
static const char *line_with_lengths(size_t text_len, size_t option_len)
{
    static char line[4096];
    char text[2048];
    char option[512];
    memset(text, 'q', text_len);
    text[text_len] = '\0';
    memset(option, 'o', option_len);
    option[option_len] = '\0';
    snprintf(line, sizeof(line), "1|%s|%s|b|c|d|A", text, option);
    return line;
}

static void test_valid_lines(void)
{
    question_record q;
    const char *error;
    CHECK(parse("1|TCP là gì?|Hướng dòng byte|Hướng thông điệp|C|D|A\n", &q, &error) == 1);
    CHECK(q.id == 1);
    CHECK(strcmp(q.text, "TCP là gì?") == 0);
    CHECK(strcmp(q.options[0], "Hướng dòng byte") == 0);
    CHECK(strcmp(q.options[3], "D") == 0);
    CHECK(q.correct == 'A');

    // CRLF, khoảng trắng quanh '|', ID lớn nhất.
    CHECK(parse("2147483647 | câu hỏi |  a | b\t| c | d | D \r\n", &q, &error) == 1);
    CHECK(q.id == 2147483647);
    CHECK(strcmp(q.text, "câu hỏi") == 0);
    CHECK(strcmp(q.options[0], "a") == 0);
    CHECK(strcmp(q.options[1], "b") == 0);
    CHECK(q.correct == 'D');

    // Ký tự 4 byte (U+1F600) là UTF-8 hợp lệ.
    CHECK(parses("3|emoji \xF0\x9F\x98\x80|a|b|c|d|B") == 1);
}

static void test_blank_and_comment_lines(void)
{
    CHECK(parses("") == 0);
    CHECK(parses("\n") == 0);
    CHECK(parses("\r\n") == 0);
    CHECK(parses("   \t  \n") == 0);
    CHECK(parses("# id|nội dung|A|B|C|D|đáp án\n") == 0);
}

static void test_invalid_lines(void)
{
    const char *bad[] = {
        "1|q|a|b|c|A",            // thiếu trường
        "1|q|a|b|c|d|A|x",        // thừa trường (nội dung chứa '|')
        "0|q|a|b|c|d|A",          // ID phải >= 1
        "-1|q|a|b|c|d|A",
        "+1|q|a|b|c|d|A",
        "1a|q|a|b|c|d|A",
        "2147483648|q|a|b|c|d|A", // vượt INT_MAX
        "|q|a|b|c|d|A",
        "1||a|b|c|d|A",           // trường rỗng
        "1|q|a| |c|d|A",          // chỉ có khoảng trắng
        "1|q|a|b|c|d|E",          // đáp án sai
        "1|q|a|b|c|d|a",
        "1|q|a|b|c|d|AB",
        "1|q|a|b|c|d|",
        "1|q\tx|a|b|c|d|A",       // ký tự điều khiển ở giữa
        "1|q\x7F|a|b|c|d|A",
        "1|q\rx|a|b|c|d|A",
        "1|\xC3|a|b|c|d|A",       // thiếu byte tiếp nối
        "1|\xC0\xAF|a|b|c|d|A",   // mã hóa dài thừa
        "1|\xE0\x80\xAF|a|b|c|d|A",
        "1|\xED\xA0\x80|a|b|c|d|A",   // surrogate U+D800
        "1|\xF4\x90\x80\x80|a|b|c|d|A",   // lớn hơn U+10FFFF
        "1|\xFF|a|b|c|d|A",
        "1|q|\x80|b|c|d|A",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        question_record q;
        const char *error;
        int result = parse(bad[i], &q, &error);
        if (result != -1 || error == NULL) {
            fprintf(stderr, "expected rejection: case %zu\n", i);
            failures++;
        }
    }
}

static void test_length_limits(void)
{
    CHECK(parses(line_with_lengths(1024, 256)) == 1);   // đúng biên
    CHECK(parses(line_with_lengths(1025, 256)) == -1);
    CHECK(parses(line_with_lengths(1024, 257)) == -1);
}

static const char *write_temp(const char *content)
{
    static char path[64];
    snprintf(path, sizeof(path), "/tmp/quiz-test-questions-XXXXXX");
    int fd = mkstemp(path);
    if (fd < 0) {
        perror("mkstemp");
        exit(1);
    }
    size_t len = strlen(content);
    if (write(fd, content, len) != (ssize_t)len) {
        perror("write");
        exit(1);
    }
    close(fd);
    return path;
}

static void test_load_file(void)
{
    question_record *questions = NULL;
    int count = 0;
    char error[256];

    const char *path = write_temp("\xEF\xBB\xBF# comment\n"
                                  "\n"
                                  "5|q5|a|b|c|d|A\r\n"
                                  "7|q7|a|b|c|d|B");   // dòng cuối không có '\n'
    CHECK(load_question_file(path, &questions, &count, error, sizeof(error)) == 0);
    CHECK(count == 2);
    if (count == 2) {
        CHECK(questions[0].id == 5 && questions[1].id == 7 && questions[1].correct == 'B');
    }
    free(questions);
    unlink(path);

    path = write_temp("1|q|a|b|c|d|A\n2|q|a|b|c|d|B\n\n1|q|a|b|c|d|C\n");
    CHECK(load_question_file(path, &questions, &count, error, sizeof(error)) == -1);
    CHECK(strcmp(error, "line 4: duplicate id 1") == 0);
    unlink(path);

    path = write_temp("1|q|a|b|c|d|A\n2|q|a|b|c|d|E\n");
    CHECK(load_question_file(path, &questions, &count, error, sizeof(error)) == -1);
    CHECK(strncmp(error, "line 2: ", 8) == 0);
    unlink(path);

    path = write_temp("# chỉ có chú thích\n\n");
    CHECK(load_question_file(path, &questions, &count, error, sizeof(error)) == -1);
    CHECK(strcmp(error, "no questions in file") == 0);
    unlink(path);

    CHECK(load_question_file("/nonexistent/questions.txt", &questions, &count,
                             error, sizeof(error)) == -1);
}

static void test_sample_file(void)
{
    // QB-01: file mẫu hợp lệ và đủ 50 câu cho phòng lớn nhất.
    question_record *questions = NULL;
    int count = 0;
    char error[256] = "";
    int result = load_question_file("data/questions.sample.txt", &questions, &count,
                                    error, sizeof(error));
    if (result != 0) {
        fprintf(stderr, "data/questions.sample.txt: %s\n", error);
    }
    CHECK(result == 0);
    CHECK(count >= 50);
    free(questions);
}

// Bộ sinh số cố định: trả lần lượt các giá trị trong sequence, hết thì lặp lại.
static const unsigned *sequence;
static size_t sequence_len;
static size_t sequence_pos;

static int fixed_random(unsigned *value)
{
    *value = sequence[sequence_pos++ % sequence_len];
    return 0;
}

static int failing_random(unsigned *value)
{
    (void)value;
    return -1;
}

static void test_pick_questions(void)
{
    // QB-04: luôn chọn phần tử cuối của phần chưa chọn. Bước 1 đổi 10<->50,
    // bước 2 lấy 10 (giờ ở cuối), bước 3 lấy 20.
    static const unsigned last[] = {4, 3, 2};
    sequence = last;
    sequence_len = 3;
    sequence_pos = 0;
    int ids[] = {10, 20, 30, 40, 50};
    CHECK(pick_questions(ids, 5, 3, fixed_random) == 0);
    CHECK(ids[0] == 50 && ids[1] == 10 && ids[2] == 20);

    // Chọn hết: kết quả là một hoán vị, không trùng.
    static const unsigned values[] = {7, 1, 12345, 0, 99, 3};
    sequence = values;
    sequence_len = 6;
    sequence_pos = 0;
    int all[10];
    for (int i = 0; i < 10; i++) {
        all[i] = i + 1;
    }
    CHECK(pick_questions(all, 10, 10, fixed_random) == 0);
    int seen[11] = {0};
    for (int i = 0; i < 10; i++) {
        CHECK(all[i] >= 1 && all[i] <= 10);
        if (all[i] >= 1 && all[i] <= 10) {
            seen[all[i]]++;
        }
    }
    for (int i = 1; i <= 10; i++) {
        CHECK(seen[i] == 1);
    }

    // Giá trị ở đoạn cuối gây lệch phân phối bị bỏ, lấy giá trị tiếp theo.
    static const unsigned biased[] = {0xFFFFFFFFu, 1};
    sequence = biased;
    sequence_len = 2;
    sequence_pos = 0;
    int two[] = {1, 2, 3};
    CHECK(pick_questions(two, 3, 1, fixed_random) == 0);
    CHECK(two[0] == 2);

    CHECK(pick_questions(ids, 5, 6, fixed_random) == -1);   // n > số câu
    CHECK(pick_questions(ids, 5, -1, fixed_random) == -1);
    CHECK(pick_questions(ids, 5, 0, fixed_random) == 0);
    CHECK(pick_questions(ids, 5, 2, failing_random) == -1);

    int real[50];
    for (int i = 0; i < 50; i++) {
        real[i] = i + 1;
    }
    CHECK(pick_questions(real, 50, 10, secure_random) == 0);
    for (int i = 0; i < 10; i++) {
        for (int j = i + 1; j < 10; j++) {
            CHECK(real[i] != real[j]);
        }
    }
}

int main(void)
{
    test_valid_lines();
    test_blank_and_comment_lines();
    test_invalid_lines();
    test_length_limits();
    test_load_file();
    test_sample_file();
    test_pick_questions();
    if (failures == 0) {
        printf("test_questions: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
