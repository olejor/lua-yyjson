# Settings: LUA, LUA_PC (pkg-config name) or LUA_CFLAGS and LUA_LIBS, PREFIX.

VERSION := $(shell cat VERSION)

LUA_PC ?= $(shell for p in luajit lua5.1 lua-5.1 lua5.4 lua-5.4 lua5.3 lua5.2 lua; do \
	pkg-config --exists $$p 2>/dev/null && echo $$p && break; done)
LUA ?= $(LUA_PC)
LUA_CFLAGS ?= $(shell pkg-config --cflags $(LUA_PC))
LUA_LIBS ?= $(shell pkg-config --libs $(LUA_PC))
LUA_ABI ?= $(shell $(LUA) -e 'print((_VERSION:match("%d%.%d")))')

PREFIX ?= /usr/local
LUA_CMOD ?= $(PREFIX)/lib/lua/$(LUA_ABI)

CC ?= cc
CLANG ?= $(firstword $(foreach c,clang clang-20 clang-19 clang-18,$(shell command -v $(c) 2>/dev/null)))
CLANG_FORMAT ?= clang-format-18
CFLAGS ?= -O2 -g
BUILD ?= build
FUZZ_SECONDS ?= 60

WARN := -Wall -Wextra -Werror=implicit-function-declaration \
	-Werror=incompatible-pointer-types -Werror=int-conversion
# The reader's depth check is `depth >= limit`: one more than DEPTH_LIMIT.
YYJSON_DEFS := -Dyyjson_api= -DYYJSON_DISABLE_FILE=1 -DYYJSON_READER_DEPTH_LIMIT=3001
DEFS := -std=gnu11 -fPIC -fvisibility=hidden -Ivendor/yyjson $(YYJSON_DEFS) \
	-DLUA_YYJSON_VERSION='"$(VERSION)"' $(LUA_CFLAGS)
SAN := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
OURS := src/lua_yyjson.c tests/alloc.c tests/fuzz/decode.c tests/fuzz/encode.c tests/fuzz/replay.c

TEST_ENV = env -u LUA_CPATH_5_2 -u LUA_CPATH_5_3 -u LUA_CPATH_5_4 LUA_CPATH="$(CURDIR)/$(1)/?.so;$$LUA_CPATH;;"

.SECONDARY:
.PHONY: all install test unit replay alloc check fmtcheck fmt warncheck deps lint asan fuzz bench

all: $(BUILD)/yyjson.so

$(BUILD) $(BUILD)/asan $(BUILD)/fuzz:
	mkdir -p $@

$(BUILD)/yyjson.o: vendor/yyjson/yyjson.c vendor/yyjson/yyjson.h Makefile | $(BUILD)
	$(CC) $(CFLAGS) $(DEFS) -c -o $@ $<

$(BUILD)/lua_yyjson.o: src/lua_yyjson.c vendor/yyjson/yyjson.h VERSION Makefile | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) $(DEFS) -c -o $@ $<

$(BUILD)/yyjson.so: $(BUILD)/lua_yyjson.o $(BUILD)/yyjson.o
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -o $@ $^ -lm

install: $(BUILD)/yyjson.so
	install -d $(DESTDIR)$(LUA_CMOD)
	install -m 0755 $(BUILD)/yyjson.so $(DESTDIR)$(LUA_CMOD)/yyjson.so

test: unit alloc replay

unit: $(BUILD)/yyjson.so
	$(call TEST_ENV,$(BUILD)) $(LUA) tests/test.lua

# Fails each allocation in turn, in the module, yyjson and Lua's allocator.
$(BUILD)/alloc: tests/alloc.c $(BUILD)/lua_yyjson.o $(BUILD)/yyjson.o
	$(CC) $(CFLAGS) $(WARN) $(DEFS) -Wl,--wrap=malloc,--wrap=realloc,--wrap=free \
		-o $@ $^ $(LUA_LIBS) -lm -ldl

alloc: $(BUILD)/alloc
	$(BUILD)/alloc

$(BUILD)/replay-%: tests/fuzz/%.c tests/fuzz/replay.c $(BUILD)/lua_yyjson.o $(BUILD)/yyjson.o
	$(CC) $(CFLAGS) $(WARN) $(DEFS) -o $@ $^ $(LUA_LIBS) -lm -ldl

replay: $(BUILD)/replay-decode $(BUILD)/replay-encode
	$(BUILD)/replay-decode tests/fuzz/corpus/decode/*
	$(BUILD)/replay-encode tests/fuzz/corpus/encode/*

$(BUILD)/asan/%.o: src/%.c vendor/yyjson/yyjson.h VERSION Makefile | $(BUILD)/asan
	$(CC) -O1 -g $(SAN) $(WARN) $(DEFS) -c -o $@ $<

$(BUILD)/asan/yyjson.o: vendor/yyjson/yyjson.c vendor/yyjson/yyjson.h Makefile | $(BUILD)/asan
	$(CC) -O1 -g $(SAN) $(DEFS) -c -o $@ $<

$(BUILD)/asan/yyjson.so: $(BUILD)/asan/lua_yyjson.o $(BUILD)/asan/yyjson.o
	$(CC) $(SAN) -shared -o $@ $^ -lm

$(BUILD)/asan/replay-%: tests/fuzz/%.c tests/fuzz/replay.c $(BUILD)/asan/lua_yyjson.o $(BUILD)/asan/yyjson.o
	$(CC) -O1 -g $(SAN) $(WARN) $(DEFS) -o $@ $^ $(LUA_LIBS) -lm -ldl

# An ordinary interpreter loads the instrumented module, so the runtime comes first.
asan: $(BUILD)/asan/yyjson.so $(BUILD)/asan/replay-decode $(BUILD)/asan/replay-encode
	$(call TEST_ENV,$(BUILD)/asan) LD_PRELOAD="$$($(CC) -print-file-name=libasan.so) $$($(CC) -print-file-name=libubsan.so)" \
		$(LUA) tests/test.lua
	$(BUILD)/asan/replay-decode tests/fuzz/corpus/decode/*
	$(BUILD)/asan/replay-encode tests/fuzz/corpus/encode/*

$(BUILD)/fuzz/%: tests/fuzz/%.c src/lua_yyjson.c vendor/yyjson/yyjson.c Makefile | $(BUILD)/fuzz
	$(CLANG) -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
		$(WARN) $(DEFS) -o $@ $(filter %.c,$^) $(LUA_LIBS) -lm -ldl

# New inputs go to $(BUILD)/fuzz, never to the committed corpus.
ifeq ($(CLANG),)
fuzz:
	@echo "fuzz: skipped, no clang"
else
fuzz: $(BUILD)/fuzz/decode $(BUILD)/fuzz/encode
	mkdir -p $(BUILD)/fuzz/new-decode $(BUILD)/fuzz/new-encode
	$(BUILD)/fuzz/decode -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -artifact_prefix=$(BUILD)/fuzz/ \
		-dict=tests/fuzz/json.dict $(BUILD)/fuzz/new-decode tests/fuzz/corpus/decode
	$(BUILD)/fuzz/encode -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -artifact_prefix=$(BUILD)/fuzz/ \
		$(BUILD)/fuzz/new-encode tests/fuzz/corpus/encode
endif

check: deps fmtcheck warncheck lint

deps:
	cd vendor && sha256sum -c --quiet SHA256SUMS

fmtcheck:
	$(CLANG_FORMAT) --dry-run -Werror $(OURS)

fmt:
	$(CLANG_FORMAT) -i $(OURS)

warncheck: | $(BUILD)
	for f in $(OURS); do $(CC) -O2 $(WARN) -Wshadow -Wstrict-prototypes -Werror $(DEFS) \
		-c -o $(BUILD)/warncheck.o $$f || exit 1; done

# The version is stated in VERSION and in the changelog.
lint:
	grep -q '^## $(VERSION) ' CHANGELOG.md

bench: $(BUILD)/yyjson.so
	$(call TEST_ENV,$(BUILD)) $(LUA) bench/bench.lua
