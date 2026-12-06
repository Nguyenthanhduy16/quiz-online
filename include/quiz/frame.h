#ifndef QUIZ_FRAME_H
#define QUIZ_FRAME_H

#include "quiz/time_util.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

enum {
    QUIZ_FRAME_HEADER = 4,
    QUIZ_FRAME_MAX = 262144,
    QUIZ_FRAME_TIMEOUT_MS = 10000,
    QUIZ_INPUT_CHUNK = 16384,
    QUIZ_IO_BUDGET = 65536,
    QUIZ_COMMAND_BUDGET = 4,
    QUIZ_OUTPUT_MAX = 1048576
};

typedef enum {
    QUIZ_IO_READY,
    QUIZ_IO_STOP,
    QUIZ_IO_EOF,
    QUIZ_IO_ERROR,
    QUIZ_IO_PROTOCOL,
    QUIZ_IO_NO_MEMORY,
    QUIZ_IO_OUTPUT_LIMIT
} QuizIO;

typedef struct {
    unsigned char header[QUIZ_FRAME_HEADER];
    size_t header_used;
    char *body;
    size_t body_size;
    size_t body_used;
    int64_t frame_started_ms;
    unsigned char chunk[QUIZ_INPUT_CHUNK];
    size_t chunk_used;
    size_t chunk_offset;
    int64_t chunk_received_ms;
} QuizInput;

typedef struct QuizOutputFrame QuizOutputFrame;

typedef struct {
    QuizOutputFrame *head;
    QuizOutputFrame *tail;
    size_t size;
} QuizOutput;

typedef QuizIO (*QuizFrameHandler)(void *context, const char *body, size_t size);
typedef ssize_t (*QuizSender)(void *context, const void *bytes, size_t size);

bool quiz_input_pending(const QuizInput *input);
int64_t quiz_input_deadline(const QuizInput *input);
bool quiz_input_expired(const QuizInput *input, int64_t now_ms);
QuizIO quiz_input_read(QuizInput *input, int fd, bool readable, QuizClock clock,
                       QuizFrameHandler handler, void *context);
void quiz_input_clear(QuizInput *input);

QuizIO quiz_output_push(QuizOutput *output, const char *body, size_t size);
QuizIO quiz_output_flush(QuizOutput *output, QuizSender sender, void *context);
ssize_t quiz_socket_send(void *context, const void *bytes, size_t size);
void quiz_output_clear(QuizOutput *output);

int quiz_set_nonblocking(int fd);
void quiz_wipe(void *buffer, size_t size);

#endif
