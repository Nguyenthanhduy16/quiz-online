#ifndef QUIZ_COMMANDS_H
#define QUIZ_COMMANDS_H

#include "quiz/server.h"

// Xử lý một dòng lệnh hoàn chỉnh của client (đã bỏ '\n'). line bị sửa khi tách token.
void handle_command(server_t *server, client_t *client, char *line);

#endif
