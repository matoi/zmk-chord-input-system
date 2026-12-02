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
CFLAGS  ?= -std=c11 -Wall -Wextra -Wvla -Wno-unused-parameter -g -O0 -DCHORDIS_HOST_TEST
ROOT    := ../..

INCLUDES := \
  -I stubs \
  -I $(ROOT)/include

SRCS := \
  $(ROOT)/behaviors/chordis_engine.c \
  $(ROOT)/behaviors/chordis_host_sync.c \
  $(ROOT)/behaviors/chordis_timing_trace.c \
  $(ROOT)/behaviors/chordis_passthrough_state.c \
  $(ROOT)/behaviors/chordis_release_retry.c \
  $(ROOT)/behaviors/chordis_sources.c \
  $(ROOT)/behaviors/chordis_state.c \
  mock_runtime.c \
  test_runner.c

ADAPTER_SRCS := \
  $(ROOT)/behaviors/behavior_cdis.c \
  $(ROOT)/behaviors/behavior_cdis_kana.c \
  $(ROOT)/behaviors/behavior_cdis_thumb.c \
  $(ROOT)/behaviors/behavior_cdis_source.c \
  $(ROOT)/behaviors/behavior_cdis_layer.c \
  $(ROOT)/behaviors/behavior_cdis_profile.c \
  $(ROOT)/behaviors/behavior_cdis_passthrough.c \
  $(ROOT)/behaviors/behavior_cdis_passthrough_hold.c \
  $(ROOT)/behaviors/behavior_cdis_passthrough_word.c \
  $(ROOT)/behaviors/chordis_char_combo.c \
  $(ROOT)/behaviors/chordis_engine.c \
  $(ROOT)/behaviors/chordis_host_sync.c \
  $(ROOT)/behaviors/chordis_timing_trace.c \
  $(ROOT)/behaviors/chordis_passthrough_state.c \
  $(ROOT)/behaviors/chordis_release_retry.c \
  $(ROOT)/behaviors/chordis_sources.c \
  $(ROOT)/behaviors/chordis_state.c \
  mock_runtime.c \
  test_adapters.c

BIN := test_runner
ADAPTER_BIN := test_adapters

.PHONY: all build run isolated clean

all: run

build: $(BIN) $(ADAPTER_BIN)

$(BIN): $(SRCS) mock_runtime.h stubs/zephyr/kernel.h
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $(SRCS)

$(ADAPTER_BIN): $(ADAPTER_SRCS) mock_runtime.h adapter_stubs/chordis_adapter_dt.h
	$(CC) $(CFLAGS) -DCHORDIS_ADAPTER_HOST_TEST -I adapter_stubs $(INCLUDES) -o $@ $(ADAPTER_SRCS)

run: $(BIN) $(ADAPTER_BIN)
	./$(BIN)
	./$(ADAPTER_BIN)

isolated:
	sh ./run_isolated.sh

clean:
	rm -f $(BIN) $(ADAPTER_BIN)
