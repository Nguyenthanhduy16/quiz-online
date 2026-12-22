// Đọc/ghi dữ liệu server bằng file text. Mỗi lần ghi viết lại cả file:
// dữ liệu nhỏ nên đơn giản hơn nhiều so với sửa từng dòng.
#include "quiz/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Ghép đường dẫn <data_dir>/<name>.
static void make_path(const server_t *server, const char *name, char *path, size_t size)
{
    snprintf(path, size, "%s/%s", server->data_dir, name);
}

static void write_hex(FILE *file, const unsigned char *bytes, int count)
{
    for (int i = 0; i < count; i++) {
        fprintf(file, "%02x", bytes[i]);
    }
}

static int read_hex(const char *text, unsigned char *bytes, int count)
{
    if ((int)strlen(text) != count * 2) {
        return -1;
    }
    for (int i = 0; i < count; i++) {
        unsigned value;
        if (sscanf(text + 2 * i, "%2x", &value) != 1) {
            return -1;
        }
        bytes[i] = (unsigned char)value;
    }
    return 0;
}

// Ghi danh sách số "1,2,3"; danh sách rỗng ghi "-".
static void write_ids(FILE *file, const int *ids, int count)
{
    if (count == 0) {
        fputc('-', file);
    }
    for (int i = 0; i < count; i++) {
        fprintf(file, i == 0 ? "%d" : ",%d", ids[i]);
    }
}

// Đọc danh sách số "1,2,3" hoặc "-". Trả về số phần tử, -1 nếu sai.
static int read_ids(char *text, int *ids, int max)
{
    if (strcmp(text, "-") == 0) {
        return 0;
    }
    int count = 0;
    char *save = NULL;
    for (char *part = strtok_r(text, ",", &save); part != NULL; part = strtok_r(NULL, ",", &save)) {
        if (count == max) {
            return -1;
        }
        ids[count++] = atoi(part);
    }
    return count;
}

static void write_users(const server_t *server, FILE *file)
{
    for (int i = 0; i < server->user_count; i++) {
        const user_t *user = &server->users[i];
        fprintf(file, "%d %s ", i + 1, user->username);
        write_hex(file, user->salt, SALT_LEN);
        fputc(' ', file);
        write_hex(file, user->hash, HASH_LEN);
        fputc('\n', file);
    }
}

static void write_attempts(const server_t *server, FILE *file)
{
    for (int i = 0; i < server->attempt_count; i++) {
        const attempt_t *a = &server->attempts[i];
        fprintf(file, "%d %d %d %s %d ", i + 1, a->user_id, a->room_id, a->status, a->correct);
        write_ids(file, a->question_ids, a->question_count);
        fprintf(file, " %s\n", a->answers);
    }
}

static void write_rooms(const server_t *server, FILE *file)
{
    for (int i = 0; i < server->room_count; i++) {
        const room_t *r = &server->rooms[i];
        fprintf(file, "%d %d %s %d %d ", i + 1, r->owner_id, r->state, r->question_count,
                r->duration_sec);
        write_ids(file, r->members, r->member_count);
        fputc('\n', file);
    }
}

// Mở <name>.tmp để ghi. Ghi xong gọi replace_file để thay file cũ.
static FILE *open_temp(const server_t *server, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.tmp", server->data_dir, name);
    return fopen(path, "w");
}

// Đóng file tạm rồi rename đè lên file thật: nếu server chết giữa lúc ghi,
// file cũ vẫn nguyên vẹn.
static int replace_file(const server_t *server, const char *name, FILE *file)
{
    char path[512];
    char temp[512];
    make_path(server, name, path, sizeof(path));
    snprintf(temp, sizeof(temp), "%s/%s.tmp", server->data_dir, name);
    int failed = ferror(file);
    if (fclose(file) != 0 || failed || rename(temp, path) != 0) {
        remove(temp);
        return -1;
    }
    return 0;
}

int storage_save(server_t *server)
{
    FILE *file = open_temp(server, "users.txt");
    if (file == NULL) {
        return -1;
    }
    write_users(server, file);
    if (replace_file(server, "users.txt", file) != 0) {
        return -1;
    }

    file = open_temp(server, "attempts.txt");
    if (file == NULL) {
        return -1;
    }
    write_attempts(server, file);
    if (replace_file(server, "attempts.txt", file) != 0) {
        return -1;
    }

    file = open_temp(server, "rooms.txt");
    if (file == NULL) {
        return -1;
    }
    write_rooms(server, file);
    return replace_file(server, "rooms.txt", file);
}

// Mở file để đọc; file chưa có (lần chạy đầu) thì trả về NULL và *missing = 1.
static FILE *open_for_load(const server_t *server, const char *name, int *missing)
{
    char path[512];
    make_path(server, name, path, sizeof(path));
    FILE *file = fopen(path, "r");
    *missing = file == NULL;
    return file;
}

static int load_users(server_t *server)
{
    int missing;
    FILE *file = open_for_load(server, "users.txt", &missing);
    if (file == NULL) {
        return missing ? 0 : -1;
    }
    char line[256], username[64], salt[64], hash[128];
    int id;
    int result = 0;
    while (result == 0 && fgets(line, sizeof(line), file) != NULL) {
        user_t *user = &server->users[server->user_count];
        if (server->user_count == MAX_USERS ||
            sscanf(line, "%d %63s %63s %127s", &id, username, salt, hash) != 4 ||
            id != server->user_count + 1 || strlen(username) >= sizeof(user->username) ||
            read_hex(salt, user->salt, SALT_LEN) != 0 || read_hex(hash, user->hash, HASH_LEN) != 0) {
            result = -1;
            break;
        }
        strcpy(user->username, username);
        server->user_count++;
    }
    fclose(file);
    return result;
}

static int load_attempts(server_t *server)
{
    int missing;
    FILE *file = open_for_load(server, "attempts.txt", &missing);
    if (file == NULL) {
        return missing ? 0 : -1;
    }
    char line[1024], status[16], ids[700], answers[64];
    int id;
    int result = 0;
    while (result == 0 && fgets(line, sizeof(line), file) != NULL) {
        attempt_t *a = &server->attempts[server->attempt_count];
        if (server->attempt_count == MAX_ATTEMPTS ||
            sscanf(line, "%d %d %d %15s %d %699s %63s", &id, &a->user_id, &a->room_id, status,
                   &a->correct, ids, answers) != 7 ||
            id != server->attempt_count + 1 || strlen(status) >= sizeof(a->status)) {
            result = -1;
            break;
        }
        a->question_count = read_ids(ids, a->question_ids, ROOM_QUESTION_MAX);
        if (a->question_count <= 0 || (int)strlen(answers) != a->question_count) {
            result = -1;
            break;
        }
        strcpy(a->status, status);
        strcpy(a->answers, answers);
        a->deadline_ms = 0;
        server->attempt_count++;
    }
    fclose(file);
    return result;
}

static int load_rooms(server_t *server)
{
    int missing;
    FILE *file = open_for_load(server, "rooms.txt", &missing);
    if (file == NULL) {
        return missing ? 0 : -1;
    }
    char line[512], state[16], members[400];
    int id;
    int result = 0;
    while (result == 0 && fgets(line, sizeof(line), file) != NULL) {
        room_t *r = &server->rooms[server->room_count];
        if (server->room_count == MAX_ROOMS ||
            sscanf(line, "%d %d %15s %d %d %399s", &id, &r->owner_id, state, &r->question_count,
                   &r->duration_sec, members) != 6 ||
            id != server->room_count + 1 || strlen(state) >= sizeof(r->state)) {
            result = -1;
            break;
        }
        r->member_count = read_ids(members, r->members, ROOM_CAPACITY);
        if (r->member_count < 0) {
            result = -1;
            break;
        }
        strcpy(r->state, state);
        server->room_count++;
    }
    fclose(file);
    return result;
}

int storage_load(server_t *server, int *aborted)
{
    if (load_users(server) != 0 || load_attempts(server) != 0 || load_rooms(server) != 0) {
        return -1;
    }
    // Bài phòng phải trỏ tới phòng có thật: commands.c tra rooms[room_id - 1] trực tiếp.
    for (int i = 0; i < server->attempt_count; i++) {
        int room_id = server->attempts[i].room_id;
        if (room_id < 0 || room_id > server->room_count) {
            return -1;
        }
    }
    // Deadline chỉ có trong RAM nên bài đang làm dở không chấm tiếp được.
    // Phòng đang thi bị gián đoạn: hủy mọi bài của phòng, kể cả bài đã nộp nhưng chưa
    // công bố, để không công bố kết quả của một kỳ thi không trọn vẹn.
    *aborted = 0;
    for (int i = 0; i < server->attempt_count; i++) {
        attempt_t *a = &server->attempts[i];
        int room_running = a->room_id > 0 &&
                           strcmp(server->rooms[a->room_id - 1].state, "RUNNING") == 0;
        if (strcmp(a->status, "ACTIVE") == 0 || (room_running && strcmp(a->status, "ABORTED") != 0)) {
            strcpy(a->status, "ABORTED");
            a->correct = -1;
            (*aborted)++;
        }
    }
    int rooms_finished = 0;
    for (int i = 0; i < server->room_count; i++) {
        if (strcmp(server->rooms[i].state, "RUNNING") == 0) {
            strcpy(server->rooms[i].state, "FINISHED");
            rooms_finished++;
        }
    }
    return *aborted > 0 || rooms_finished > 0 ? storage_save(server) : 0;
}
