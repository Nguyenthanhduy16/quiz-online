#include "quiz/frame.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

struct QuizOutputFrame {
    QuizOutputFrame *next;
    size_t size;
    size_t offset;
    unsigned char bytes[];
};

void quiz_wipe(void *buffer, size_t size)
{
    volatile unsigned char *bytes = buffer;
    while (size-- > 0) {
        *bytes++ = 0;
    }
}

static size_t smaller(size_t a, size_t b)
{
    return a < b ? a : b;
}

static bool would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

bool quiz_input_pending(const QuizInput *input)
{
    return input->chunk_offset < input->chunk_used;
}

int64_t quiz_input_deadline(const QuizInput *input)
{
    return input->header_used == 0 ? INT64_MAX : input->frame_started_ms + QUIZ_FRAME_TIMEOUT_MS;
}

bool quiz_input_expired(const QuizInput *input, int64_t now_ms)
{
    return now_ms >= quiz_input_deadline(input);
}

static QuizIO consume_chunk(QuizInput *input, size_t *commands,
                            QuizFrameHandler handler, void *context)
{
    while (quiz_input_pending(input) && *commands < QUIZ_COMMAND_BUDGET) {
        const unsigned char *bytes = input->chunk + input->chunk_offset;
        size_t available = input->chunk_used - input->chunk_offset;
        if (input->header_used < QUIZ_FRAME_HEADER) {
            if (input->header_used == 0) {
                input->frame_started_ms = input->chunk_received_ms;
            }

            size_t take = smaller(available, QUIZ_FRAME_HEADER - input->header_used);
            memcpy(input->header + input->header_used, bytes, take);
            input->header_used += take;
            input->chunk_offset += take;
            if (input->header_used < QUIZ_FRAME_HEADER) {
                return QUIZ_IO_READY;
            }

            uint32_t network_size;
            memcpy(&network_size, input->header, sizeof(network_size));
            input->body_size = ntohl(network_size);
            if (input->body_size == 0 || input->body_size > QUIZ_FRAME_MAX) {
                return QUIZ_IO_PROTOCOL;
            }
            input->body = malloc(input->body_size);
            if (input->body == NULL) {
                return QUIZ_IO_NO_MEMORY;
            }
            continue;
        }

        size_t take = smaller(available, input->body_size - input->body_used);
        memcpy(input->body + input->body_used, bytes, take);
        quiz_wipe(input->chunk + input->chunk_offset, take);
        input->body_used += take;
        input->chunk_offset += take;
        if (input->body_used == input->body_size) {
            QuizIO result = handler(context, input->body, input->body_size);
            quiz_wipe(input->body, input->body_size);
            free(input->body);
            input->body = NULL;
            input->body_used = 0;
            input->header_used = 0;
            ++*commands;
            if (result != QUIZ_IO_READY) {
                return result;
            }
        }
    }
    return QUIZ_IO_READY;
}

QuizIO quiz_input_read(QuizInput *input, int fd, bool readable, QuizClock clock,
                       QuizFrameHandler handler, void *context)
{
    size_t commands = 0;
    size_t bytes_read = 0;
    for (size_t calls = 0; calls <= QUIZ_IO_BUDGET / QUIZ_INPUT_CHUNK; ++calls) {
        QuizIO result = consume_chunk(input, &commands, handler, context);
        if (result != QUIZ_IO_READY || commands == QUIZ_COMMAND_BUDGET ||
            !readable || bytes_read == QUIZ_IO_BUDGET) {
            return result;
        }

        size_t limit = smaller(QUIZ_INPUT_CHUNK, QUIZ_IO_BUDGET - bytes_read);
        ssize_t count = recv(fd, input->chunk, limit, 0);
        if (count == 0) {
            return QUIZ_IO_EOF;
        }
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return would_block() ? QUIZ_IO_READY : QUIZ_IO_ERROR;
        }
        bytes_read += (size_t)count;
        input->chunk_offset = 0;
        input->chunk_used = (size_t)count;
        input->chunk_received_ms = quiz_now(clock);
    }
    return consume_chunk(input, &commands, handler, context);
}

void quiz_input_clear(QuizInput *input)
{
    quiz_wipe(input->body, input->body_used);
    free(input->body);
    quiz_wipe(input, sizeof(*input));
}

QuizIO quiz_output_push(QuizOutput *output, const char *body, size_t size)
{
    if (size == 0 || size > QUIZ_FRAME_MAX) {
        return QUIZ_IO_PROTOCOL;
    }
    size_t frame_size = QUIZ_FRAME_HEADER + size;
    if (frame_size > QUIZ_OUTPUT_MAX - output->size) {
        return QUIZ_IO_OUTPUT_LIMIT;
    }
    QuizOutputFrame *frame = malloc(sizeof(*frame) + frame_size);
    if (frame == NULL) {
        return QUIZ_IO_NO_MEMORY;
    }
    *frame = (QuizOutputFrame){.size = frame_size};
    uint32_t network_size = htonl((uint32_t)size);
    memcpy(frame->bytes, &network_size, sizeof(network_size));
    memcpy(frame->bytes + QUIZ_FRAME_HEADER, body, size);

    if (output->tail == NULL) {
        output->head = frame;
    } else {
        output->tail->next = frame;
    }
    output->tail = frame;
    output->size += frame_size;
    return QUIZ_IO_READY;
}

static void pop_frame(QuizOutput *output)
{
    QuizOutputFrame *frame = output->head;
    output->head = frame->next;
    if (output->head == NULL) {
        output->tail = NULL;
    }
    quiz_wipe(frame->bytes, frame->size);
    free(frame);
}

QuizIO quiz_output_flush(QuizOutput *output, QuizSender sender, void *context)
{
    size_t sent = 0;
    for (size_t calls = 0; output->head != NULL && sent < QUIZ_IO_BUDGET && calls < 256;
         ++calls) {
        QuizOutputFrame *frame = output->head;
        size_t limit = smaller(frame->size - frame->offset, QUIZ_IO_BUDGET - sent);
        ssize_t count = sender(context, frame->bytes + frame->offset, limit);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return would_block() ? QUIZ_IO_READY : QUIZ_IO_ERROR;
        }
        if (count == 0) {
            return QUIZ_IO_ERROR;
        }
        frame->offset += (size_t)count;
        sent += (size_t)count;
        output->size -= (size_t)count;
        if (frame->offset == frame->size) {
            pop_frame(output);
        }
    }
    return QUIZ_IO_READY;
}

ssize_t quiz_socket_send(void *context, const void *bytes, size_t size)
{
    int fd = *(const int *)context;
    return send(fd, bytes, size, MSG_NOSIGNAL);
}

void quiz_output_clear(QuizOutput *output)
{
    while (output->head != NULL) {
        pop_frame(output);
    }
    output->size = 0;
}

int quiz_set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}
