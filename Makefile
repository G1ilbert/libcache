# libcache Makefile
# ----------------------------------------------------------------------
#   make            -> build/libcache.so + build/libcache.a
#   make debug      -> as above with -DDEBUG -fsanitize=address,undefined
#   make test       -> build + run all tests
#   make bench      -> run the benchmark
#   make node       -> build the Node.js N-API addon
#   make clean      -> remove build artifacts
#   make install    -> copy headers + .so to /usr/local
# ----------------------------------------------------------------------

CC          ?= cc
PREFIX      ?= /usr/local
BUILD       := build
INCLUDE_DIR := include
SRC_DIR     := src
TEST_DIR    := tests
BENCH_DIR   := benchmark

CFLAGS_COMMON := -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -fPIC -pthread -I$(INCLUDE_DIR)
LDFLAGS_COMMON := -pthread

CFLAGS_RELEASE := $(CFLAGS_COMMON) -O2 -fvisibility=hidden -DNDEBUG
CFLAGS_DEBUG   := $(CFLAGS_COMMON) -O0 -g3 -DDEBUG -fsanitize=address,undefined
LDFLAGS_DEBUG  := $(LDFLAGS_COMMON) -fsanitize=address,undefined

# Default target uses release flags. `make debug` overrides via the goal.
ifeq ($(MAKECMDGOALS),debug)
  CFLAGS  := $(CFLAGS_DEBUG)
  LDFLAGS := $(LDFLAGS_DEBUG)
else
  CFLAGS  := $(CFLAGS_RELEASE)
  LDFLAGS := $(LDFLAGS_COMMON)
endif

SOURCES := $(SRC_DIR)/memory_pool.c \
           $(SRC_DIR)/hash_map.c    \
           $(SRC_DIR)/lru_cache.c   \
           $(SRC_DIR)/cache_api.c   \
           $(SRC_DIR)/thread_safe.c

OBJECTS := $(patsubst $(SRC_DIR)/%.c,$(BUILD)/%.o,$(SOURCES))

LIB_SO := $(BUILD)/libcache.so
LIB_A  := $(BUILD)/libcache.a

TESTS := test_memory_pool test_hash_map test_lru_cache test_thread_safety test_ttl
TEST_BINS := $(addprefix $(BUILD)/,$(TESTS))

BENCH_BIN := $(BUILD)/bench

.PHONY: all debug test bench node clean install dirs

all: dirs $(LIB_SO) $(LIB_A)

debug: dirs $(LIB_SO) $(LIB_A)

dirs:
	@mkdir -p $(BUILD)

$(BUILD)/%.o: $(SRC_DIR)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB_SO): $(OBJECTS)
	$(CC) -shared $^ -o $@ $(LDFLAGS)

$(LIB_A): $(OBJECTS)
	ar rcs $@ $^

# Each test links statically against libcache.a so it's standalone.
$(BUILD)/%: $(TEST_DIR)/%.c $(LIB_A)
	$(CC) $(CFLAGS) $< $(LIB_A) -o $@ $(LDFLAGS)

test: dirs $(LIB_A) $(TEST_BINS)
	@echo ""
	@echo "==================== libcache test suite ===================="
	@pass=0; fail=0; for t in $(TEST_BINS); do \
	  echo ">>> $$t"; \
	  if $$t; then pass=$$((pass+1)); else fail=$$((fail+1)); fi; \
	  echo ""; \
	done; \
	echo "============================================================"; \
	echo "passed: $$pass   failed: $$fail"; \
	test $$fail -eq 0

$(BENCH_BIN): $(BENCH_DIR)/bench.c $(LIB_A)
	$(CC) $(CFLAGS_RELEASE) $< $(LIB_A) -o $@ $(LDFLAGS_COMMON)

bench: dirs $(BENCH_BIN)
	@$(BENCH_BIN)

node:
	cd bindings/node && npm install --build-from-source

clean:
	rm -rf $(BUILD)
	rm -rf bindings/node/build bindings/node/node_modules

install: all
	install -d $(DESTDIR)$(PREFIX)/lib
	install -d $(DESTDIR)$(PREFIX)/include/libcache
	install -m 0755 $(LIB_SO) $(DESTDIR)$(PREFIX)/lib/
	install -m 0644 $(LIB_A)  $(DESTDIR)$(PREFIX)/lib/
	install -m 0644 $(INCLUDE_DIR)/*.h $(DESTDIR)$(PREFIX)/include/libcache/
	@echo "Installed to $(DESTDIR)$(PREFIX)"
