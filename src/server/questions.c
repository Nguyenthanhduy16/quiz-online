#include "quiz/questions.h"

#include <limits.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELD_COUNT 7

// Kiểm tra s là UTF-8 hợp lệ: không có byte lẻ, dạng mã hóa dài thừa,
// surrogate (U+D800..U+DFFF) hay mã lớn hơn U+10FFFF.
static int valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p != '\0') {
        unsigned char c = *p;
        int extra;
        unsigned code;
        if (c < 0x80) {
            p++;
            continue;
        } else if (c >= 0xC2 && c <= 0xDF) {
            extra = 1;
            code = c & 0x1F;
        } else if (c >= 0xE0 && c <= 0xEF) {
            extra = 2;
            code = c & 0x0F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            extra = 3;
            code = c & 0x07;
        } else {
            return 0;   // 0x80-0xC1 hoặc 0xF5-0xFF không thể đứng đầu ký tự
        }
        for (int i = 1; i <= extra; i++) {
            if ((p[i] & 0xC0) != 0x80) {
                return 0;   // thiếu byte tiếp nối (kể cả gặp '\0')
            }
            code = (code << 6) | (p[i] & 0x3F);
        }
        if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) ||
            (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF) {
            return 0;
        }
        p += extra + 1;
    }
    return 1;
}

// Bỏ dấu cách/tab ở hai đầu, trả về con trỏ tới phần còn lại.
static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    return s;
}

// Kiểm tra một trường văn bản rồi chép vào out (out có ít nhất max + 1 byte).
static int copy_text(const char *field, size_t max, char *out, const char **error)
{
    size_t len = strlen(field);
    if (len == 0) {
        *error = "empty field";
        return -1;
    }
    if (len > max) {
        *error = max == QUESTION_TEXT_MAX ? "question text longer than 1024 bytes"
                                          : "option longer than 256 bytes";
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)field[i];
        if (c < 0x20 || c == 0x7F) {
            *error = "control character in text";
            return -1;
        }
    }
    if (!valid_utf8(field)) {
        *error = "invalid UTF-8";
        return -1;
    }
    memcpy(out, field, len + 1);
    return 0;
}

static int parse_id(const char *field, int *id)
{
    if (*field == '\0' || strspn(field, "0123456789") != strlen(field)) {
        return -1;
    }
    char *end;
    long value = strtol(field, &end, 10);
    if (value < 1 || value > INT_MAX) {
        return -1;   // strtol trả LONG_MAX khi tràn, cũng bị chặn ở đây
    }
    *id = (int)value;
    return 0;
}

int parse_question_line(char *line, question_record *question, const char **error)
{
    size_t len = strlen(line);
    if (len > 0 && line[len - 1] == '\n') {
        line[--len] = '\0';
    }
    if (len > 0 && line[len - 1] == '\r') {
        line[--len] = '\0';
    }
    if (line[strspn(line, " \t")] == '\0' || line[0] == '#') {
        return 0;
    }

    char *fields[FIELD_COUNT];
    int count = 0;
    char *start = line;
    for (;;) {
        if (count == FIELD_COUNT) {
            *error = "expected 7 fields separated by '|'";
            return -1;
        }
        fields[count++] = start;
        char *bar = strchr(start, '|');
        if (bar == NULL) {
            break;
        }
        *bar = '\0';
        start = bar + 1;
    }
    if (count != FIELD_COUNT) {
        *error = "expected 7 fields separated by '|'";
        return -1;
    }
    for (int i = 0; i < FIELD_COUNT; i++) {
        fields[i] = trim(fields[i]);
    }

    if (parse_id(fields[0], &question->id) != 0) {
        *error = "id must be an integer from 1 to 2147483647";
        return -1;
    }
    if (copy_text(fields[1], QUESTION_TEXT_MAX, question->text, error) != 0) {
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        if (copy_text(fields[2 + i], OPTION_TEXT_MAX, question->options[i], error) != 0) {
            return -1;
        }
    }
    const char *answer = fields[6];
    if (strlen(answer) != 1 || answer[0] < 'A' || answer[0] > 'D') {
        *error = "correct answer must be A, B, C or D";
        return -1;
    }
    question->correct = answer[0];
    return 1;
}

int load_question_file(const char *path, question_record **questions, int *count,
                       char *error, size_t error_size)
{
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        snprintf(error, error_size, "cannot open file");
        return -1;
    }

    question_record *list = NULL;
    int used = 0;
    int capacity = 0;
    int line_number = 0;
    char *line = NULL;
    size_t line_size = 0;
    int failed = 0;

    ssize_t length;
    while ((length = getline(&line, &line_size, file)) >= 0) {
        line_number++;
        if (memchr(line, '\0', (size_t)length) != NULL) {
            snprintf(error, error_size, "line %d: unexpected NUL byte", line_number);
            failed = 1;
            break;
        }
        char *text = line;
        if (line_number == 1 && strncmp(text, "\xEF\xBB\xBF", 3) == 0) {
            text += 3;   // BOM UTF-8 do một số trình soạn thảo thêm vào
        }

        question_record question;
        const char *reason = NULL;
        int result = parse_question_line(text, &question, &reason);
        if (result == 0) {
            continue;
        }
        if (result < 0) {
            snprintf(error, error_size, "line %d: %s", line_number, reason);
            failed = 1;
            break;
        }
        for (int i = 0; i < used; i++) {
            if (list[i].id == question.id) {
                snprintf(error, error_size, "line %d: duplicate id %d", line_number, question.id);
                failed = 1;
                break;
            }
        }
        if (failed) {
            break;
        }
        if (used == QUESTION_FILE_MAX) {
            snprintf(error, error_size, "line %d: more than %d questions",
                     line_number, QUESTION_FILE_MAX);
            failed = 1;
            break;
        }
        if (used == capacity) {
            int new_capacity = capacity == 0 ? 64 : capacity * 2;
            question_record *bigger = realloc(list, (size_t)new_capacity * sizeof(*list));
            if (bigger == NULL) {
                snprintf(error, error_size, "out of memory");
                failed = 1;
                break;
            }
            list = bigger;
            capacity = new_capacity;
        }
        list[used++] = question;
    }

    if (!failed && ferror(file)) {
        snprintf(error, error_size, "read error");
        failed = 1;
    }
    if (!failed && used == 0) {
        snprintf(error, error_size, "no questions in file");
        failed = 1;
    }
    free(line);
    fclose(file);
    if (failed) {
        free(list);
        return -1;
    }
    *questions = list;
    *count = used;
    return 0;
}

int secure_random(unsigned *value)
{
    return RAND_bytes((unsigned char *)value, (int)sizeof(*value)) == 1 ? 0 : -1;
}

// Số ngẫu nhiên đều trong 0..n-1: loại các giá trị ở đoạn cuối không chia hết cho n.
static int random_below(unsigned n, random_source next_random, unsigned *result)
{
    unsigned limit = UINT_MAX - UINT_MAX % n;
    unsigned value;
    do {
        if (next_random(&value) != 0) {
            return -1;
        }
    } while (value >= limit);
    *result = value % n;
    return 0;
}

int pick_questions(int *ids, int total, int count, random_source next_random)
{
    if (count < 0 || count > total) {
        return -1;
    }
    for (int i = 0; i < count; i++) {
        unsigned offset;
        if (random_below((unsigned)(total - i), next_random, &offset) != 0) {
            return -1;
        }
        int j = i + (int)offset;   // chọn một ID trong phần chưa chọn ids[i..total-1]
        int tmp = ids[i];
        ids[i] = ids[j];
        ids[j] = tmp;
    }
    return 0;
}
