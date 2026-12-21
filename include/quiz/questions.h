// Ngân hàng câu hỏi: đọc file "id|nội dung|A|B|C|D|đáp án" (docs/04-DU_LIEU.md).
#ifndef QUIZ_QUESTIONS_H
#define QUIZ_QUESTIONS_H

#include <stddef.h>

#define QUESTION_TEXT_MAX 1024   // byte, không tính '\0'
#define OPTION_TEXT_MAX 256

typedef struct {
    int id;
    char text[QUESTION_TEXT_MAX + 1];
    char options[4][OPTION_TEXT_MAX + 1];   // A, B, C, D
    char correct;                           // 'A'..'D'
} question_record;

// Đọc một dòng. line bị sửa (tách trường tại '|').
// Trả về 1 nếu đọc được một câu, 0 nếu là dòng trống/chú thích,
// -1 nếu sai định dạng (khi đó *error trỏ tới lý do).
int parse_question_line(char *line, question_record *question, const char **error);

// Đọc cả file. Thành công: trả về 0, *questions là mảng malloc (người gọi free),
// *count >= 1. Lỗi: trả về -1, error chứa "line <n>: <lý do>".
int load_question_file(const char *path, question_record **questions, int *count,
                       char *error, size_t error_size);

#endif
