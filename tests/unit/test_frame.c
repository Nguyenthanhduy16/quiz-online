#include "quiz/protocol.h"

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
    unsigned char bytes[8192];
    size_t used;
    size_t calls;
    bool simulate_short_send;
} Capture;

static ssize_t capture_send(void *context, const void *bytes, size_t size)
{
    Capture *capture = context;
    ++capture->calls;
    if (capture->simulate_short_send) {
        if (capture->calls == 2 || capture->calls == 3) {
            errno = capture->calls == 2 ? EINTR : EAGAIN;
            return -1;
        }
        if (capture->calls == 1 && size > 3) {
            size = 3;
        }
    }
    assert(capture->used + size <= sizeof(capture->bytes));
    memcpy(capture->bytes + capture->used, bytes, size);
    capture->used += size;
    return (ssize_t)size;
}

typedef struct {
    const char *lines[3];
    size_t received;
} ExpectedRequests;

static QuizIO receive_request(void *context, const char *body, size_t size)
{
    ExpectedRequests *expected = context;
    assert(expected->received < 3);
    assert(size == strlen(expected->lines[expected->received]));
    assert(memcmp(expected->lines[expected->received], body, size) == 0);
    QuizRequest request;
    assert(quiz_request_parse(body, size, &request) == QUIZ_REQUEST_VALID);
    assert(request.id == (int)expected->received + 1);
    cJSON_Delete(request.message);
    ++expected->received;
    return QUIZ_IO_READY;
}

static int64_t fake_time(void *context)
{
    return *(int64_t *)context;
}

static void test_fragmented_and_coalesced(void)
{
    FILE *fixture = fopen("tests/fixtures/protocol.ndjson", "r");
    assert(fixture != NULL);
    char lines[4][256];
    for (size_t i = 0; i < 4; ++i) {
        assert(fgets(lines[i], sizeof(lines[i]), fixture) != NULL);
        lines[i][strcspn(lines[i], "\n")] = '\0';
    }
    fclose(fixture);

    QuizIncoming incoming;
    assert(quiz_incoming_parse(lines[3], strlen(lines[3]), &incoming));
    assert(incoming.seq == 1 && strcmp(incoming.event, "ROOM_FINISHED") == 0);
    cJSON_Delete(incoming.message);

    QuizOutput output = {0};
    size_t expected_wire_size = 0;
    for (size_t i = 0; i < 3; ++i) {
        size_t size = strlen(lines[i]);
        assert(quiz_output_push(&output, lines[i], size) == QUIZ_IO_READY);
        expected_wire_size += QUIZ_FRAME_HEADER + size;
    }
    Capture wire = {.simulate_short_send = true};
    /* NET-04. A short write, EINTR and EAGAIN must preserve every byte. */
    assert(quiz_output_flush(&output, capture_send, &wire) == QUIZ_IO_READY);
    assert(wire.used == 3 && output.size == expected_wire_size - 3);
    assert(quiz_output_flush(&output, capture_send, &wire) == QUIZ_IO_READY);
    assert(output.size == 0 && wire.used == expected_wire_size);

    size_t offset = 0;
    for (size_t i = 0; i < 3; ++i) {
        uint32_t length;
        memcpy(&length, wire.bytes + offset, sizeof(length));
        assert(ntohl(length) == strlen(lines[i]));
        assert(memcmp(wire.bytes + offset + QUIZ_FRAME_HEADER, lines[i], strlen(lines[i])) == 0);
        offset += QUIZ_FRAME_HEADER + strlen(lines[i]);
    }

    int sockets[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    assert(quiz_set_nonblocking(sockets[0]) == 0);
    QuizInput input = {0};
    ExpectedRequests expected = {{lines[0], lines[1], lines[2]}, 0};
    int64_t now = 100;
    QuizClock clock = {fake_time, &now};
    /* NET-01/02. Keep the first header fragmented and the last frame incomplete. */
    size_t cuts[] = {1, 1, 2, wire.used - 5, 1};
    size_t completed[] = {0, 0, 0, 2, 3};
    offset = 0;
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); ++i) {
        assert(write(sockets[1], wire.bytes + offset, cuts[i]) == (ssize_t)cuts[i]);
        assert(quiz_input_read(&input, sockets[0], true, clock,
                               receive_request, &expected) == QUIZ_IO_READY);
        assert(expected.received == completed[i]);
        offset += cuts[i];
        if (i == 0) {
            assert(!quiz_input_expired(&input, now + QUIZ_FRAME_TIMEOUT_MS - 1));
            assert(quiz_input_expired(&input, now + QUIZ_FRAME_TIMEOUT_MS));
        }
        ++now;
    }
    assert(offset == wire.used && !quiz_input_expired(&input, now + QUIZ_FRAME_TIMEOUT_MS));
    quiz_input_clear(&input);
    quiz_output_clear(&output);
    close(sockets[0]);
    close(sockets[1]);
}

static void expect_request(const char *body, QuizRequestStatus status)
{
    QuizRequest request;
    assert(quiz_request_parse(body, strlen(body), &request) == status);
    cJSON_Delete(request.message);
}

static void test_request_validation(void)
{
    /* NET-03. Compare decoded keys and enforce strict UTF-8 and integer spelling. */
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":2147483647,\"op\":\"PING\",\"data\":{}} ",
                   QUIZ_REQUEST_VALID);
    expect_request("{\"\\u0076\":1,\"kind\":\"REQUEST\",\"\\u0069d\":1,\"op\":\"PING\",\"data\":{}}",
                   QUIZ_REQUEST_VALID);
    expect_request("{\"v\":2,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":{}}",
                   QUIZ_REQUEST_UNSUPPORTED);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":{},\"extra\":true}",
                   QUIZ_REQUEST_INVALID);
    expect_request("{\"v\":1e0,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":[]}",
                   QUIZ_REQUEST_INVALID);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1.0,\"op\":\"PING\",\"data\":{}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":2147483648,\"op\":\"PING\",\"data\":{}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":01,\"op\":\"PING\",\"data\":{}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":{\"x\":1,\"\\u0078\":2}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"\\u0000\",\"data\":{}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"\xc0\xaf\",\"data\":{}}",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":{}} trailing",
                   QUIZ_REQUEST_FATAL);
    expect_request("{\"v\":1,\"kind\":\"REQUEST\",\"id\":1,\"op\":\"PING\",\"data\":{\"x\":[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]}}",
                   QUIZ_REQUEST_FATAL);
}

static void test_queue_limit(void)
{
    QuizOutput output = {0};
    char body[QUIZ_FRAME_MAX] = {0};
    assert(quiz_output_push(&output, body, 0) == QUIZ_IO_PROTOCOL);
    assert(quiz_output_push(&output, body, sizeof(body) + 1) == QUIZ_IO_PROTOCOL);
    for (int i = 0; i < 4; ++i) {
        assert(quiz_output_push(&output, body, sizeof(body) - QUIZ_FRAME_HEADER) == QUIZ_IO_READY);
    }
    assert(output.size == QUIZ_OUTPUT_MAX);
    assert(quiz_output_push(&output, body, 1) == QUIZ_IO_OUTPUT_LIMIT);
    quiz_output_clear(&output);
}

int main(void)
{
    test_request_validation();
    test_fragmented_and_coalesced();
    test_queue_limit();
    puts("Frame and protocol unit tests passed");
    return 0;
}
