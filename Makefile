CC ?= gcc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Iinclude
LDFLAGS ?= -l:libcrypto.so.3

ifeq ($(ASAN),1)
BUILD := build-asan
CFLAGS += -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS += -fsanitize=address,undefined
else
BUILD := build
endif

CFLAGS += -D_GNU_SOURCE

LIB_SRCS := src/util.c src/crypto.c src/cdc.c src/lz.c src/repo.c src/manifest.c src/snapshot.c src/http.c
LIB_OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRCS))
ALL_OBJS := $(LIB_OBJS) $(BUILD)/main.o

.PHONY: all clean test fuzz bench

all: backupd

backupd: $(ALL_OBJS)
	$(CC) $(CFLAGS) $(ALL_OBJS) -o backupd $(LDFLAGS)

$(BUILD)/%.o: src/%.c include/backupd.h src/bd_internal.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_backupd: tests/test_backupd.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) tests/test_backupd.c $(LIB_OBJS) -o $@ $(LDFLAGS)

$(BUILD)/test_fuzz: tests/test_fuzz.c $(LIB_OBJS) | $(BUILD)
	$(CC) $(CFLAGS) tests/test_fuzz.c $(LIB_OBJS) -o $@ $(LDFLAGS)

test: backupd $(BUILD)/test_backupd
	./$(BUILD)/test_backupd
	bash tests/integration.sh ./backupd

fuzz: $(BUILD)/test_fuzz
	./$(BUILD)/test_fuzz 400

bench: backupd
	python3 tests/bench.py ./backupd

clean:
	rm -rf build build-asan backupd
