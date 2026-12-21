// Phần dùng chung cho client và server: bộ đệm tách dòng và vài hàm mạng nhỏ.
#ifndef QUIZ_COMMON_H
#define QUIZ_COMMON_H

#include <stddef.h>
#include <stdint.h>

#define REQUEST_LINE_MAX 512    // client -> server, tính cả '\n'
#define SERVER_LINE_MAX 4096    // server -> client, tính cả '\n'

// Bộ đệm nhận của một socket (hoặc stdin). TCP là dòng byte: một lần recv()
// có thể chứa nửa dòng hoặc nhiều dòng, nên phải gom lại rồi tách theo '\n'.
typedef struct {
    char data[SERVER_LINE_MAX];
    size_t len;          // số byte đang có trong data
    size_t max_line;     // độ dài tối đa một dòng, tính cả '\n'
    int skipping;        // 1: đang bỏ phần còn lại của một dòng quá dài
} line_buffer;

void line_buffer_init(line_buffer *buffer, size_t max_line);

// Thêm byte vào cuối bộ đệm (dùng trong unit test). Trả về -1 nếu không còn chỗ.
int line_buffer_append(line_buffer *buffer, const char *bytes, size_t count);

// Lấy một dòng hoàn chỉnh ra out (bỏ '\n' và '\r' cuối, thêm '\0').
// out phải có ít nhất max_line byte.
// Trả về 1 nếu lấy được một dòng, 0 nếu chưa đủ dòng,
// -1 nếu dòng dài quá max_line (phần đó bị bỏ).
int line_buffer_take(line_buffer *buffer, char *out, size_t out_size);

int set_nonblocking(int fd);
int send_all(int fd, const char *data, size_t len);

int64_t now_ms(void);    // đồng hồ monotonic, dùng để tính hết giờ
int64_t wall_ms(void);   // giờ thực (Unix ms), dùng khi ghi log

#endif
