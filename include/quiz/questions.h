// Ngân hàng câu hỏi: đọc/kiểm tra file seed và chọn đề không lặp (docs/04-DU_LIEU.md mục 6).
#ifndef QUIZ_QUESTIONS_H
#define QUIZ_QUESTIONS_H

#include <stddef.h>

#define QUESTION_TEXT_MAX 1024   // byte, không tính '\0'
#define OPTION_TEXT_MAX 256
#define QUESTION_FILE_MAX 5000   // số câu tối đa trong một file seed

typedef struct {
    int id;
    char text[QUESTION_TEXT_MAX + 1];
    char options[4][OPTION_TEXT_MAX + 1];   // A, B, C, D
    char correct;                           // 'A'..'D'
} question_record;

// Kiểm tra một dòng của file seed. line bị sửa (tách trường tại '|').
// Trả về 1 nếu đọc được một câu, 0 nếu là dòng trống/chú thích,
// -1 nếu sai định dạng (khi đó *error trỏ tới lý do).
int parse_question_line(char *line, question_record *question, const char **error);

// Đọc và kiểm tra cả file. Thành công: trả về 0, *questions là mảng malloc
// (người gọi free), *count >= 1. Lỗi: trả về -1, error chứa "line <n>: <lý do>".
int load_question_file(const char *path, question_record **questions, int *count,
                       char *error, size_t error_size);

// Nguồn số ngẫu nhiên: ghi vào *value, trả về 0 nếu thành công.
typedef int (*random_source)(unsigned *value);

int secure_random(unsigned *value);   // dùng RAND_bytes của OpenSSL

// Xáo trộn Fisher-Yates một phần: sau khi gọi, ids[0..count-1] là count ID
// được chọn ngẫu nhiên, không trùng. Trả về -1 nếu count ngoài 0..total
// hoặc nguồn ngẫu nhiên lỗi.
int pick_questions(int *ids, int total, int count, random_source next_random);

#endif
