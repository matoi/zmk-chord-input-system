#!/bin/sh

set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
test_tmp=$(mktemp -d "${TMPDIR:-/tmp}/chordis-host-tests.XXXXXX")
trap 'find "$test_tmp" -depth -delete' EXIT HUP INT TERM

test_cc=${CC:-cc}

compile_runner() {
    output=$1
    shift
    "$test_cc" -std=c11 -Wall -Wextra -Werror -Wvla -Wno-unused-parameter -g -O1 \
        -fsanitize=address,undefined -fno-omit-frame-pointer \
        -DCHORDIS_HOST_TEST "$@" \
        "-I$repo_root/tests/host/stubs" "-I$repo_root/include" \
        -o "$output" \
        "$repo_root/behaviors/chordis_engine.c" \
        "$repo_root/behaviors/chordis_host_sync.c" \
        "$repo_root/behaviors/chordis_timing_trace.c" \
        "$repo_root/behaviors/chordis_passthrough_state.c" \
        "$repo_root/behaviors/chordis_release_retry.c" \
        "$repo_root/behaviors/chordis_sources.c" \
        "$repo_root/behaviors/chordis_state.c" \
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

# Compile and run the behavior adapter + DT listener suite under the same
# sanitizers. Uses adapter_stubs ahead of stubs so the real behavior_cdis*.c
# files and engine listeners build unmodified against DT test fixtures.
"$test_cc" -std=c11 -Wall -Wextra -Werror -Wvla -Wno-unused-parameter -g -O1 \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DCHORDIS_HOST_TEST -DCHORDIS_ADAPTER_HOST_TEST \
    "-I$repo_root/tests/host/adapter_stubs" \
    "-I$repo_root/tests/host/stubs" \
    "-I$repo_root/include" \
    -o "$test_tmp/test_adapters" \
    "$repo_root/behaviors/behavior_cdis.c" \
    "$repo_root/behaviors/behavior_cdis_kana.c" \
    "$repo_root/behaviors/behavior_cdis_thumb.c" \
    "$repo_root/behaviors/behavior_cdis_source.c" \
    "$repo_root/behaviors/behavior_cdis_layer.c" \
    "$repo_root/behaviors/behavior_cdis_profile.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough_hold.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough_word.c" \
    "$repo_root/behaviors/chordis_char_combo.c" \
    "$repo_root/behaviors/chordis_engine.c" \
    "$repo_root/behaviors/chordis_host_sync.c" \
    "$repo_root/behaviors/chordis_timing_trace.c" \
    "$repo_root/behaviors/chordis_passthrough_state.c" \
    "$repo_root/behaviors/chordis_release_retry.c" \
    "$repo_root/behaviors/chordis_sources.c" \
    "$repo_root/behaviors/chordis_state.c" \
    "$repo_root/tests/host/mock_runtime.c" \
    "$repo_root/tests/host/test_adapters.c"
"$test_tmp/test_adapters"

# Embedded stack-frame & VLA guard (compiled without ASan so sanitizer redzones
# do not distort stack frames). 384 B on 64-bit host corresponds to <= 256 B on
# 32-bit ARM (which CMakeLists.txt enforces directly via -Wstack-usage=256).
for src in \
    "$repo_root/behaviors/behavior_cdis.c" \
    "$repo_root/behaviors/behavior_cdis_kana.c" \
    "$repo_root/behaviors/behavior_cdis_thumb.c" \
    "$repo_root/behaviors/behavior_cdis_source.c" \
    "$repo_root/behaviors/behavior_cdis_layer.c" \
    "$repo_root/behaviors/behavior_cdis_profile.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough_hold.c" \
    "$repo_root/behaviors/behavior_cdis_passthrough_word.c" \
    "$repo_root/behaviors/chordis_char_combo.c" \
    "$repo_root/behaviors/chordis_engine.c" \
    "$repo_root/behaviors/chordis_host_sync.c" \
    "$repo_root/behaviors/chordis_timing_trace.c" \
    "$repo_root/behaviors/chordis_passthrough_state.c" \
    "$repo_root/behaviors/chordis_release_retry.c" \
    "$repo_root/behaviors/chordis_sources.c" \
    "$repo_root/behaviors/chordis_state.c"
do
    "$test_cc" -std=c11 -O2 -Wall -Wextra -Werror -Wvla \
        -Wframe-larger-than=384 -Wno-unused-parameter \
        -DCHORDIS_HOST_TEST -DCHORDIS_ADAPTER_HOST_TEST \
        "-I$repo_root/tests/host/adapter_stubs" \
        "-I$repo_root/tests/host/stubs" \
        "-I$repo_root/include" \
        -c "$src" -o "$test_tmp/$(basename "$src").lint.o"
done

# Static guard: firmware sources must not use heap allocation or alloca().
if grep -En '\b(k_malloc|k_calloc|k_aligned_alloc|malloc|calloc|realloc|alloca)\s*\(' \
    "$repo_root"/behaviors/*.c; then
    echo "firmware sources must not use dynamic heap allocation or alloca()" >&2
    exit 1
fi

combo_count=$(awk '
    /cdis_combo_[^:[:space:]]+:/ { count++ }
    END { print count + 0 }
' "$repo_root"/dts/behaviors/char-combos-*.dtsi "$repo_root"/dts/behaviors/cdis-naginata.dtsi)
if [ "$combo_count" -ne 123 ]; then
    echo "naginata preset combo count changed: expected documented count 123, got $combo_count" >&2
    exit 1
fi

shingeta_combo_count=$(awk '
    /cdis_combo_sg_[^:[:space:]]+:/ { count++ }
    END { print count + 0 }
' "$repo_root"/dts/behaviors/cdis-shingeta.dtsi)
if [ "$shingeta_combo_count" -ne 109 ]; then
    echo "shingeta preset combo count changed: expected documented count 109, got $shingeta_combo_count" >&2
    exit 1
fi

# Static guard complementing test_adapters: pin the critical ordering contract
# in behavior_cdis_passthrough_word.c so pending kana always commits before
# either the IME key or passthrough provider is activated.
awk '
    /static int pt_word_binding_pressed/ { in_binding = 1 }
    in_binding && /chordis_engine_commit_before_external_binding/ {
        commit_line = NR
    }
    in_binding && !ime_line &&
        /raise_zmk_keycode_state_changed_from_encoded/ {
        ime_line = NR
    }
    in_binding && /chordis_passthrough_state_acquire/ {
        acquire_line = NR
    }
    /static int pt_word_binding_released/ {
        if (!commit_line || !ime_line || !acquire_line ||
            commit_line >= ime_line || commit_line >= acquire_line) {
            exit 1
        }
        checked = 1
        exit 0
    }
    END {
        if (!checked) {
            exit 1
        }
    }
' "$repo_root/behaviors/behavior_cdis_passthrough_word.c" || {
    echo "passthrough-word must commit pending kana before activation" >&2
    exit 1
}
