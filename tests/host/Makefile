# Host test build for nicola_engine.
#
# Compiles the engine source against stub Zephyr/ZMK headers, links with the
# mock runtime, and runs the test binary.
#
# Usage:
#   make            # build and run
#   make build      # build only
#   make clean

CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -Wno-unused-parameter -g -O0 -DCHORDIS_HOST_TEST
ROOT    := ../..

INCLUDES := \
  -I stubs \
  -I $(ROOT)/include

SRCS := \
  $(ROOT)/behaviors/chordis_engine.c \
  $(ROOT)/behaviors/chordis_host_sync.c \
  $(ROOT)/behaviors/chordis_passthrough_state.c \
  $(ROOT)/behaviors/chordis_release_retry.c \
  mock_runtime.c \
  test_runner.c

BIN := test_runner

.PHONY: all build run isolated clean

all: run

build: $(BIN)

$(BIN): $(SRCS) mock_runtime.h stubs/zephyr/kernel.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $(SRCS)

run: $(BIN)
	./$(BIN)

isolated:
	sh ./run_isolated.sh

clean:
	rm -f $(BIN)
