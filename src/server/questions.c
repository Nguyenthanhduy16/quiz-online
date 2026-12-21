#include "quiz/questions.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELD_COUNT 7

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

// Chép một trường văn bản vào out (out có ít nhất max + 1 byte).
static int copy_text(const char *field, size_t max, char *out, const char **error)
{
    size_t len = strlen(field);
    if (len == 0) {
        *error = "empty field";
        return -1;
    }
    if (len > max) {
        *error = "field too long";
        return -1;
    }
    memcpy(out, field, len + 1);
    return 0;
}

int parse_question_line(char *line, question_record *question, const char **error)
{
    line[strcspn(line, "\r\n")] = '\0';
    if (line[strspn(line, " \t")] == '\0' || line[0] == '#') {
        return 0;
    }

    char *fields[FIELD_COUNT];
    int count = 0;
    for (char *start = line; start != NULL; count++) {
        if (count == FIELD_COUNT) {
            *error = "expected 7 fields separated by '|'";
            return -1;
        }
        char *bar = strchr(start, '|');
        if (bar != NULL) {
            *bar = '\0';
        }
        fields[count] = trim(start);
        start = bar == NULL ? NULL : bar + 1;
    }
    if (count != FIELD_COUNT) {
        *error = "expected 7 fields separated by '|'";
        return -1;
    }

    // Chỉ chấp nhận chữ số; strtol trả LONG_MAX khi tràn nên cũng bị chặn bởi INT_MAX.
    long id = strtol(fields[0], NULL, 10);
    if (*fields[0] == '\0' || strspn(fields[0], "0123456789") != strlen(fields[0]) ||
        id < 1 || id > INT_MAX) {
        *error = "id must be an integer from 1 to 2147483647";
        return -1;
    }
    question->id = (int)id;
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
    int line_number = 0;
    char line[4096];
    int failed = 0;
    while (!failed && fgets(line, sizeof(line), file) != NULL) {
        line_number++;
        question_record question;
        const char *reason = NULL;
        int result = parse_question_line(line, &question, &reason);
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
            }
        }
        // Tăng mảng từng câu một: file câu hỏi nhỏ và chỉ đọc một lần.
        question_record *bigger = failed ? NULL : realloc(list, (size_t)(used + 1) * sizeof(*list));
        if (bigger == NULL) {
            if (!failed) {
                snprintf(error, error_size, "out of memory");
            }
            failed = 1;
            break;
        }
        list = bigger;
        list[used++] = question;
    }
    fclose(file);

    if (!failed && used == 0) {
        snprintf(error, error_size, "no questions in file");
        failed = 1;
    }
    if (failed) {
        free(list);
        return -1;
    }
    *questions = list;
    *count = used;
    return 0;
}
