CC = gcc
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
BUILD_DIR ?= build
BIN_DIR ?= bin
CPPFLAGS += -Iinclude -D_XOPEN_SOURCE=700
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wpedantic

CJSON_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags libcjson)
CJSON_LIBS ?= $(shell $(PKG_CONFIG) --libs libcjson)
SQLITE_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags sqlite3)
SQLITE_LIBS ?= $(shell $(PKG_CONFIG) --libs sqlite3)
CRYPTO_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags libcrypto)
CRYPTO_LIBS ?= $(shell $(PKG_CONFIG) --libs libcrypto)

COMMON := frame protocol time_util
COMMON_OBJS := $(addprefix $(BUILD_DIR)/src/common/,$(addsuffix .o,$(COMMON)))
SERVER_OBJS := $(addprefix $(BUILD_DIR)/src/server/,main.o event_loop.o repository.o audit_log.o auth.o auth_workers.o)
CLIENT_OBJS := $(BUILD_DIR)/src/client/main.o
TEST_OBJS := $(addprefix $(BUILD_DIR)/tests/unit/,test_frame.o test_repository.o test_session.o)
TEST_BINS := $(TEST_OBJS:.o=)

.PHONY: all test test-integration test-sanitize
all: $(BIN_DIR)/quiz_server $(BIN_DIR)/quiz_client

$(BIN_DIR)/quiz_server: $(SERVER_OBJS) $(COMMON_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ $(CJSON_LIBS) $(SQLITE_LIBS) $(CRYPTO_LIBS) -pthread $(LDLIBS) -o $@

$(BIN_DIR)/quiz_client: $(CLIENT_OBJS) $(COMMON_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) $^ $(CJSON_LIBS) $(LDLIBS) -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CJSON_CFLAGS) $(SQLITE_CFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

# Embed the migration so the installed binary works from any directory.
$(BUILD_DIR)/migration_001.h: migrations/001_init.sql
	@mkdir -p $(@D)
	$(PYTHON) -c 'import pathlib, sys; sql = pathlib.Path(sys.argv[1]).read_bytes(); print(",\n".join(", ".join(map(str, sql[i:i+24])) for i in range(0, len(sql), 24)) + ",\n0")' $< > $@.tmp
	mv $@.tmp $@

$(BUILD_DIR)/src/server/repository.o: CPPFLAGS += -I$(BUILD_DIR)
$(BUILD_DIR)/src/server/repository.o: $(BUILD_DIR)/migration_001.h
$(BUILD_DIR)/src/server/auth_workers.o: CPPFLAGS += $(CRYPTO_CFLAGS) -pthread

$(BUILD_DIR)/tests/unit/test_frame: $(BUILD_DIR)/tests/unit/test_frame.o $(COMMON_OBJS)
	$(CC) $(LDFLAGS) $^ $(CJSON_LIBS) $(LDLIBS) -o $@

$(BUILD_DIR)/tests/unit/test_repository: $(BUILD_DIR)/tests/unit/test_repository.o $(BUILD_DIR)/src/server/repository.o
	$(CC) $(LDFLAGS) $^ $(SQLITE_LIBS) $(LDLIBS) -o $@

$(BUILD_DIR)/tests/unit/test_session: $(BUILD_DIR)/tests/unit/test_session.o $(COMMON_OBJS) $(addprefix $(BUILD_DIR)/src/server/,auth.o auth_workers.o repository.o)
	$(CC) $(LDFLAGS) $^ $(CJSON_LIBS) $(SQLITE_LIBS) $(CRYPTO_LIBS) -pthread $(LDLIBS) -o $@

test: $(TEST_BINS)
	$(BUILD_DIR)/tests/unit/test_frame
	$(BUILD_DIR)/tests/unit/test_repository
	$(BUILD_DIR)/tests/unit/test_session

test-integration: all
	QUIZ_BIN_DIR="$(abspath $(BIN_DIR))" $(PYTHON) -m unittest discover -s tests/integration -v

test-sanitize:
	$(MAKE) BUILD_DIR=$(BUILD_DIR)/sanitize BIN_DIR=$(BUILD_DIR)/sanitize/bin \
	    CFLAGS='-O1 -g -std=c11 -Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-pie' \
	    LDFLAGS='-fsanitize=address,undefined -no-pie' test test-integration

-include $(COMMON_OBJS:.o=.d) $(SERVER_OBJS:.o=.d) $(CLIENT_OBJS:.o=.d) $(TEST_OBJS:.o=.d)

$(BUILD_DIR)/tests/unit/test_line_buffer: $(BUILD_DIR)/tests/unit/test_line_buffer.o $(BUILD_DIR)/src/common/common.o
	$(CC) $(LDFLAGS) $^ -o $@

.PHONY: test-line-buffer
test-line-buffer: $(BUILD_DIR)/tests/unit/test_line_buffer
	$<

test: test-line-buffer

-include $(BUILD_DIR)/tests/unit/test_line_buffer.d $(BUILD_DIR)/src/common/common.d

$(BUILD_DIR)/tests/unit/test_db: $(BUILD_DIR)/tests/unit/test_db.o $(BUILD_DIR)/src/server/db.o $(BUILD_DIR)/src/common/common.o
	$(CC) $(LDFLAGS) $^ $(SQLITE_LIBS) -o $@

.PHONY: test-db
test-db: $(BUILD_DIR)/tests/unit/test_db
	$<

test: test-db

-include $(BUILD_DIR)/tests/unit/test_db.d $(BUILD_DIR)/src/server/db.d

$(BUILD_DIR)/quiz_client_text: $(BUILD_DIR)/src/client/client.o $(BUILD_DIR)/src/common/common.o
	$(CC) $(LDFLAGS) $^ -o $@

-include $(BUILD_DIR)/src/client/client.d
