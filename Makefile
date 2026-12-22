CC = gcc
PYTHON ?= python3
BUILD_DIR ?= build
BIN_DIR ?= bin

CFLAGS ?= -O2 -g
ALL_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic $(CFLAGS)
ALL_CPPFLAGS = -Iinclude -D_POSIX_C_SOURCE=200809L $(CPPFLAGS)
SERVER_LIBS = -lcrypto

COMMON_OBJ = $(BUILD_DIR)/src/common/common.o
SERVER_OBJS = $(addprefix $(BUILD_DIR)/src/server/,main.o server.o commands.o auth.o storage.o log.o questions.o attempts.o) $(COMMON_OBJ)
CLIENT_OBJS = $(BUILD_DIR)/src/client/client.o $(COMMON_OBJ)
TESTS = $(addprefix $(BUILD_DIR)/tests/unit/,test_line_buffer test_auth test_storage test_questions test_attempts)

.PHONY: all test test-integration test-sanitize clean
all: $(BIN_DIR)/quiz_server $(BIN_DIR)/quiz_client

$(BIN_DIR)/quiz_server: $(SERVER_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ $(SERVER_LIBS) -o $@

$(BIN_DIR)/quiz_client: $(CLIENT_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(ALL_CPPFLAGS) $(ALL_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/tests/unit/test_line_buffer: $(BUILD_DIR)/tests/unit/test_line_buffer.o $(COMMON_OBJ)
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/tests/unit/test_auth: $(BUILD_DIR)/tests/unit/test_auth.o $(BUILD_DIR)/src/server/auth.o
	$(CC) $(LDFLAGS) $^ -lcrypto -o $@

$(BUILD_DIR)/tests/unit/test_storage: $(BUILD_DIR)/tests/unit/test_storage.o $(BUILD_DIR)/src/server/storage.o
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/tests/unit/test_attempts: $(BUILD_DIR)/tests/unit/test_attempts.o $(BUILD_DIR)/src/server/attempts.o
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/tests/unit/test_questions: $(BUILD_DIR)/tests/unit/test_questions.o $(BUILD_DIR)/src/server/questions.o
	$(CC) $(LDFLAGS) $^ -o $@

test: $(TESTS)
	@for t in $(TESTS); do echo "== $$t"; $$t || exit 1; done

# PRA-03 và test thi phòng dùng cùng mã server, chỉ rút ngắn thời lượng luyện tập và hạ mức tối thiểu của phòng.
$(BUILD_DIR)/tests/commands_short.o: src/server/commands.c
	@mkdir -p $(@D)
	$(CC) $(ALL_CPPFLAGS) $(ALL_CFLAGS) -DPRACTICE_DURATION_SEC=2 -DROOM_MIN_DURATION_SEC=1 -MMD -MP -c $< -o $@

$(BIN_DIR)/quiz_server_short: $(filter-out $(BUILD_DIR)/src/server/commands.o,$(SERVER_OBJS)) $(BUILD_DIR)/tests/commands_short.o
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ $(SERVER_LIBS) -o $@

test-integration: all $(BIN_DIR)/quiz_server_short
	QUIZ_BIN_DIR="$(abspath $(BIN_DIR))" $(PYTHON) -m unittest discover -s tests/integration -v

test-sanitize:
	$(MAKE) BUILD_DIR=$(BUILD_DIR)/sanitize BIN_DIR=$(BUILD_DIR)/sanitize/bin \
	    CFLAGS='-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer' \
	    LDFLAGS='$(LDFLAGS) -fsanitize=address,undefined' test test-integration

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)

-include $(SERVER_OBJS:.o=.d) $(CLIENT_OBJS:.o=.d) $(TESTS:=.d)
-include $(BUILD_DIR)/tests/commands_short.d
