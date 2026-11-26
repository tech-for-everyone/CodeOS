# Host-side build/test for the in-tree ArkUI runtime.
# The CodeOS payload is built by kernel/userspace/Makefile from the same
# sources; this target only exercises them against a hosted libc.
CC ?= clang
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -Iinclude
BUILD ?= build

SRCS = $(wildcard src/*.c)
TEST = $(BUILD)/layout_test
MUTANT = $(BUILD)/layout_test_mutant

.PHONY: all check clean
all: $(TEST)

$(BUILD):
	mkdir -p $(BUILD)

$(TEST): $(SRCS) tests/layout_test.c include/arkui.h | $(BUILD)
	$(CC) $(CFLAGS) tests/layout_test.c $(SRCS) -o $@

$(MUTANT): $(SRCS) tests/layout_test.c include/arkui.h | $(BUILD)
	$(CC) $(CFLAGS) -DARKUI_TEST_MUTANT tests/layout_test.c $(SRCS) -o $@

check: $(TEST) $(MUTANT)
	@./$(TEST)
	@if ./$(MUTANT) >/dev/null 2>&1; then \
	    echo "arkui: negative control unexpectedly PASSED"; exit 1; \
	else \
	    echo "arkui: negative control failed as expected"; \
	fi

clean:
	rm -rf $(BUILD)
