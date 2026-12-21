// Lưu dữ liệu ra file text trong server->data_dir, mỗi bản ghi một dòng:
//   users.txt     <id> <username> <salt hex> <hash hex>
//   attempts.txt  <id> <user_id> <room_id> <status> <correct> <id1,id2,...> <answers>
//   rooms.txt     <id> <owner_id> <state> <questions> <seconds> <member1,member2,...|->
#ifndef QUIZ_STORAGE_H
#define QUIZ_STORAGE_H

#include "quiz/server.h"

// Đọc cả ba file (file chưa có coi như rỗng). Bài ACTIVE của lần chạy trước
// không còn deadline nên chuyển thành ABORTED; *aborted là số bài bị hủy.
// Trả về 0 nếu thành công, -1 nếu file sai định dạng.
int storage_load(server_t *server, int *aborted);

// Ghi lại cả ba file: ghi ra file .tmp rồi rename để không bao giờ còn file ghi dở.
// Trả về 0 nếu thành công.
int storage_save(server_t *server);

#endif
