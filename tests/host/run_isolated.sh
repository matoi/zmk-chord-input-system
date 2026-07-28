#!/bin/sh

set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
test_tmp=$(mktemp -d "${TMPDIR:-/tmp}/chordis-host-tests.XXXXXX")
trap 'find "$test_tmp" -depth -delete' EXIT HUP INT TERM

test_cc=${CC:-cc}

compile_runner() {
    output=$1
    shift
    "$test_cc" -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -g -O1 \
        -fsanitize=address,undefined -fno-omit-frame-pointer \
        -DCHORDIS_HOST_TEST "$@" \
        "-I$repo_root/tests/host/stubs" "-I$repo_root/include" \
        -o "$output" \
        "$repo_root/behaviors/chordis_engine.c" \
        "$repo_root/behaviors/chordis_passthrough_state.c" \
        "$repo_root/tests/host/mock_runtime.c" \
        "$repo_root/tests/host/test_runner.c"
}

compile_runner "$test_tmp/test_runner"
"$test_tmp/test_runner"

# Exercise the lowest supported tracker capacity and the dedicated exhaustion
# recovery scenario under the same sanitizers.
compile_runner "$test_tmp/test_tracker_overflow" \
    -DCONFIG_ZMK_CHORDIS_MAX_TRACKERS=2
"$test_tmp/test_tracker_overflow" --tracker-overflow

combo_count=$(awk '
    /compatible = "zmk,chord-input-char-combo"/ { count++ }
    END { print count + 0 }
' "$repo_root"/dts/behaviors/char-combos-*.dtsi)
if [ "$combo_count" -ne 84 ]; then
    echo "preset combo count changed: expected documented count 84, got $combo_count" >&2
    exit 1
fi
