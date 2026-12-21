// Unit test cho storage.c: ghi rồi đọc lại users/attempts/rooms (DATA-01, DATA-02).
#include "quiz/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

// static: server_t chứa các mảng dữ liệu lớn.
static server_t saved;
static server_t loaded;

static void write_file(const char *dir, const char *name, const char *content)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *file = fopen(path, "w");
    fputs(content, file);
    fclose(file);
}

static void fill(server_t *server)
{
    server->user_count = 2;
    strcpy(server->users[0].username, "alice");
    strcpy(server->users[1].username, "bob");
    for (int i = 0; i < SALT_LEN; i++) {
        server->users[0].salt[i] = (unsigned char)i;
        server->users[1].salt[i] = (unsigned char)(255 - i);
    }
    memset(server->users[0].hash, 0xAB, HASH_LEN);
    memset(server->users[1].hash, 0x01, HASH_LEN);

    server->attempt_count = 2;
    attempt_t *done = &server->attempts[0];
    done->user_id = 1;
    strcpy(done->status, "SUBMITTED");
    done->question_count = 3;
    done->question_ids[0] = 7;
    done->question_ids[1] = 2;
    done->question_ids[2] = 40;
    strcpy(done->answers, "A-C");
    done->correct = 2;
    attempt_t *active = &server->attempts[1];
    active->user_id = 2;
    active->room_id = 1;
    strcpy(active->status, "ACTIVE");
    active->question_count = 1;
    active->question_ids[0] = 5;
    strcpy(active->answers, "-");
    active->correct = -1;

    server->room_count = 2;
    room_t *waiting = &server->rooms[0];
    waiting->owner_id = 1;
    strcpy(waiting->state, "WAITING");
    waiting->question_count = 10;
    waiting->duration_sec = 60;
    waiting->member_count = 2;
    waiting->members[0] = 2;
    waiting->members[1] = 3;
    room_t *empty = &server->rooms[1];
    empty->owner_id = 2;
    strcpy(empty->state, "FINISHED");
    empty->question_count = 1;
    empty->duration_sec = 30;
}

static void test_save_and_load(const char *dir)
{
    saved.data_dir = dir;
    loaded.data_dir = dir;
    fill(&saved);
    CHECK(storage_save(&saved) == 0);

    int aborted = -1;
    CHECK(storage_load(&loaded, &aborted) == 0);
    CHECK(loaded.user_count == 2);
    CHECK(strcmp(loaded.users[1].username, "bob") == 0);
    CHECK(memcmp(loaded.users[0].salt, saved.users[0].salt, SALT_LEN) == 0);
    CHECK(memcmp(loaded.users[1].hash, saved.users[1].hash, HASH_LEN) == 0);

    CHECK(loaded.attempt_count == 2);
    const attempt_t *done = &loaded.attempts[0];
    CHECK(done->user_id == 1 && done->room_id == 0 && done->correct == 2);
    CHECK(strcmp(done->status, "SUBMITTED") == 0);
    CHECK(done->question_count == 3 && done->question_ids[2] == 40);
    CHECK(strcmp(done->answers, "A-C") == 0);

    // DATA-02: bài ACTIVE của lần chạy trước bị hủy và được ghi lại.
    CHECK(aborted == 1);
    CHECK(strcmp(loaded.attempts[1].status, "ABORTED") == 0);

    CHECK(loaded.room_count == 2);
    CHECK(loaded.rooms[0].member_count == 2 && loaded.rooms[0].members[1] == 3);
    CHECK(strcmp(loaded.rooms[0].state, "WAITING") == 0);
    CHECK(loaded.rooms[1].member_count == 0 && loaded.rooms[1].duration_sec == 30);

    // Lần đọc sau thấy ABORTED trong file, không còn bài nào để hủy.
    memset(&loaded, 0, sizeof(loaded));
    loaded.data_dir = dir;
    CHECK(storage_load(&loaded, &aborted) == 0);
    CHECK(aborted == 0 && strcmp(loaded.attempts[1].status, "ABORTED") == 0);
}

static void test_missing_and_bad_files(const char *dir)
{
    char path[256];
    const char *names[] = {"users.txt", "attempts.txt", "rooms.txt"};
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        unlink(path);
    }
    // Lần chạy đầu: chưa có file nào.
    int aborted;
    memset(&loaded, 0, sizeof(loaded));
    loaded.data_dir = dir;
    CHECK(storage_load(&loaded, &aborted) == 0);
    CHECK(loaded.user_count == 0 && loaded.attempt_count == 0 && loaded.room_count == 0);

    // ID phải liên tiếp từ 1.
    write_file(dir, "users.txt", "2 alice 00 00\n");
    memset(&loaded, 0, sizeof(loaded));
    loaded.data_dir = dir;
    CHECK(storage_load(&loaded, &aborted) == -1);
    snprintf(path, sizeof(path), "%s/users.txt", dir);
    unlink(path);

    // Số đáp án phải bằng số câu.
    write_file(dir, "attempts.txt", "1 1 0 SUBMITTED 0 1,2 A\n");
    memset(&loaded, 0, sizeof(loaded));
    loaded.data_dir = dir;
    CHECK(storage_load(&loaded, &aborted) == -1);
    snprintf(path, sizeof(path), "%s/attempts.txt", dir);
    unlink(path);
}

int main(void)
{
    char dir[64];
    snprintf(dir, sizeof(dir), "/tmp/quiz-test-storage-%d", (int)getpid());
    if (mkdir(dir, 0700) != 0) {
        perror("mkdir");
        return 1;
    }
    test_save_and_load(dir);
    test_missing_and_bad_files(dir);
    rmdir(dir);
    if (failures == 0) {
        printf("test_storage: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
