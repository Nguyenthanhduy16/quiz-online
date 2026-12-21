#ifndef QUIZ_COMMANDS_H
#define QUIZ_COMMANDS_H

#include "quiz/server.h"

// Xử lý một dòng lệnh hoàn chỉnh của client (đã bỏ '\n'). line bị sửa khi tách token.
void handle_command(server_t *server, client_t *client, char *line);

// Chấm và chốt các bài ACTIVE đã tới deadline, gửi EVENT RESULT cho người đang online.
// Vòng poll gọi hàm này sau mỗi lần thức dậy, kể cả khi không client nào gửi lệnh.
void check_deadlines(server_t *server, int64_t now);

#endif
