/*
 * Host test runner for nicola_engine.
 *
 * Builds and runs scenarios in-process. Each scenario:
 *   1. Resets engine + mock state
 *   2. Drives input via chordis_on_char_pressed/released, nicola_on_thumb_*
 *   3. Optionally advances time by firing pending timers
 *   4. Asserts captured event log matches expected
 *
 * Run with `make` (see Makefile in this directory).
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "mock_runtime.h"

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/timing_trace.h>
#include <zmk-chordis/keys.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/passthrough_word_defaults.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>
#include <dt-bindings/zmk/keys.h>     /* BSPC, LEFT, RIGHT etc. for NC_KEY tests */
#include <dt-bindings/zmk/modifiers.h>

/* ── HID encoding (matches stubs/dt-bindings/zmk/keys.h) ──────── */

#define HID_PAGE_KEY 0x07
#define ENC(code)    (((uint32_t)HID_PAGE_KEY << 16) | ((uint32_t)(code) & 0xFFFF))
#define ENC_S(code)  LS(ENC(code))

/* ASCII → USB HID usage. Only letters and space needed for these tests. */
static uint32_t ascii_to_encoded(char c) {
    if (c >= 'a' && c <= 'z') return ENC(0x04 + (c - 'a'));
    if (c == ' ')             return ENC(0x2C);
    return 0;
}

/* ── Test harness ─────────────────────────────────────────── */

static int         tests_run    = 0;
static int         tests_failed = 0;
static const char *current_test = NULL;
static bool        current_failed = false;

/* Return the singleton engine to a neutral state between scenarios. The
 * explicit releases also exercise harmless late-release handling. */
static void test_state_cleanup(void) {
    mock_binding_release_error = 0;
    mock_binding_press_error = 0;
    chordis_engine_flush(0);
    /* Release both sides — noop if not active, but always clears thumb_physically_held */
    struct zmk_behavior_binding_event ev = { .position = 0, .timestamp = 0 };
    chordis_on_thumb_released(CHORDIS_SHIFT_0, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_1, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_2, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_3, ev);
    /* Restore HT globals to engine static defaults so tests that mutate
     * them never leak into subsequent cases. */
    chordis_engine_set_globals(200, 0, 30);
    chordis_engine_set_ht_defaults(CHORDIS_HT_FLAVOR_BALANCED, false);
    chordis_engine_set_require_prior_idle_global(0);
    chordis_engine_reset_test_state();
    chordis_clear_active_layer();
    chordis_pt_word_deactivate_silent();
    chordis_sources_clear();
    chordis_set_current_source_id(0);
    chordis_host_sync_init();
}

#define TEST_BEGIN(name) do {                                \
    current_test = (name);                                   \
    current_failed = false;                                  \
    tests_run++;                                             \
    test_state_cleanup();                                    \
    mock_reset();                                            \
} while (0)

#define TEST_END() do {                                      \
    if (!current_failed) fprintf(stderr, "PASS: %s\n", current_test); \
} while (0)

#define FAIL(fmt, ...) do {                                  \
    fprintf(stderr, "FAIL: %s — " fmt "\n", current_test, ##__VA_ARGS__); \
    mock_dump_log();                                         \
    tests_failed++;                                          \
    current_failed = true;                                   \
    return;                                                  \
} while (0)

#define CHECK(cond, fmt, ...) do {                           \
    if (!(cond)) FAIL(fmt, ##__VA_ARGS__);                   \
} while (0)

/* Assert that a single raw keycode tap (press+release) was emitted,
 * starting at mock_event_log[offset]. Returns the next offset. */
static int expect_raw_keycode_at(int offset, uint32_t encoded, const char *label) {
    if (offset + 1 >= mock_event_count) {
        fprintf(stderr, "FAIL: %s — expected raw keycode 0x%08x (%s) but log ended at idx=%d (count=%d)\n",
                current_test, encoded, label, offset, mock_event_count);
        mock_dump_log();
        tests_failed++;
        current_failed = true;
        return offset;
    }
    if (mock_event_log[offset].kind     != MOCK_EVT_KEYCODE_PRESS   ||
        mock_event_log[offset + 1].kind != MOCK_EVT_KEYCODE_RELEASE ||
        mock_event_log[offset].value    != encoded                  ||
        mock_event_log[offset + 1].value != encoded) {
        fprintf(stderr, "FAIL: %s — at idx %d: expected raw keycode 0x%08x (%s), "
                "got kind=%d/0x%08x + kind=%d/0x%08x\n",
                current_test, offset, encoded, label,
                mock_event_log[offset].kind, mock_event_log[offset].value,
                mock_event_log[offset + 1].kind, mock_event_log[offset + 1].value);
        mock_dump_log();
        tests_failed++;
        current_failed = true;
        return offset;
    }
    return offset + 2;
}

/* Convenience: assert exactly one raw keycode tap was emitted (total 2 events). */
static void expect_raw_keycode(uint32_t encoded, const char *label) {
    expect_raw_keycode_at(0, encoded, label);
    if (!current_failed && mock_event_count != 2) {
        fprintf(stderr, "FAIL: %s — expected exactly 2 events for raw keycode %s, got %d\n",
                current_test, label, mock_event_count);
        mock_dump_log();
        tests_failed++;
        current_failed = true;
    }
}

/* Assert the captured keycode events starting at offset match the given
 * romaji string. Each character expands to PRESS+RELEASE of its encoded
 * keycode. Returns the next unread offset. */
static int expect_romaji_at(int offset, const char *expected) {
    int idx = offset;
    for (const char *p = expected; *p; p++) {
        uint32_t enc = ascii_to_encoded(*p);
        if (!enc) {
            fprintf(stderr, "test bug: unmappable ASCII '%c'\n", *p);
            tests_failed++;
            current_failed = true;
            return idx;
        }
        if (idx + 1 >= mock_event_count) {
            fprintf(stderr, "FAIL: %s — expected '%s' but log ended at idx=%d (count=%d)\n",
                    current_test, expected, idx, mock_event_count);
            mock_dump_log();
            tests_failed++;
            current_failed = true;
            return idx;
        }
        if (mock_event_log[idx].kind     != MOCK_EVT_KEYCODE_PRESS   ||
            mock_event_log[idx + 1].kind != MOCK_EVT_KEYCODE_RELEASE ||
            mock_event_log[idx].value    != enc                      ||
            mock_event_log[idx + 1].value != enc) {
            fprintf(stderr, "FAIL: %s — at char '%c' (idx %d): expected press/release of 0x%08x\n",
                    current_test, *p, idx, enc);
            mock_dump_log();
            tests_failed++;
            current_failed = true;
            return idx;
        }
        idx += 2;
    }
    return idx;
}

/* Assert the captured keycode events match the given romaji string.
 * Each character expands to PRESS+RELEASE of its encoded keycode. */
static void expect_romaji(const char *expected) {
    int idx = expect_romaji_at(0, expected);
    if (idx != mock_event_count) {
        fprintf(stderr, "FAIL: %s — trailing events (expected %d, got %d)\n",
                current_test, idx, mock_event_count);
        mock_dump_log();
        tests_failed++;
        current_failed = true;
    }
}

/* ── Input helpers ────────────────────────────────────────── */

static void press_kana(const uint32_t kana[CHORDIS_KANA_SLOTS], uint32_t position, int64_t ts) {
    mock_advance_time(ts);
    struct zmk_behavior_binding_event ev = { .position = position, .timestamp = ts };
    chordis_on_char_pressed(kana, ev, NULL);
}

__attribute__((unused))
static void press_kana_ht(const uint32_t kana[CHORDIS_KANA_SLOTS], uint32_t position,
                          int64_t ts, const struct chordis_hold_config *hold) {
    mock_advance_time(ts);
    struct zmk_behavior_binding_event ev = { .position = position, .timestamp = ts };
    chordis_on_char_pressed(kana, ev, hold);
}

__attribute__((unused))
static void press_char_ht(uint32_t k0, uint32_t position, int64_t ts,
                          const struct chordis_hold_config *hold) {
    uint32_t kana[CHORDIS_KANA_SLOTS] = { k0, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana_ht(kana, position, ts, hold);
}

static void press_char(uint32_t k0, uint32_t position, int64_t ts) {
    uint32_t kana[CHORDIS_KANA_SLOTS] = { k0, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(kana, position, ts);
}

__attribute__((unused))
static void press_char_with_shift(uint32_t k0, uint32_t kshift0, uint32_t position, int64_t ts) {
    uint32_t kana[CHORDIS_KANA_SLOTS] = { k0, kshift0, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(kana, position, ts);
}

static void release_char(uint32_t position, int64_t ts) {
    mock_advance_time(ts);
    struct zmk_behavior_binding_event ev = { .position = position, .timestamp = ts };
    chordis_on_char_released(ev);
}

static struct zmk_behavior_binding dummy_thumb_tap = {
    .behavior_dev = "dummy", .param1 = 0x20, .param2 = 0,  /* 0x20 = fake SPACE marker */
};

static void press_thumb(enum chordis_thumb_side side, uint32_t position, int64_t ts) {
    mock_advance_time(ts);
    struct zmk_behavior_binding_event ev = { .position = position, .timestamp = ts };
    chordis_on_thumb_pressed(side, &dummy_thumb_tap, ev);
}

static void release_thumb(enum chordis_thumb_side side, uint32_t position, int64_t ts) {
    mock_advance_time(ts);
    struct zmk_behavior_binding_event ev = { .position = position, .timestamp = ts };
    chordis_on_thumb_released(side, ev);
}

static struct k_work_delayable *find_active_timer_due_at(int64_t due_at_ms) {
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        if (mock_timers[i].active &&
            mock_timers[i].due_at_ms == due_at_ms) {
            return mock_timers[i].work;
        }
    }
    return NULL;
}

/*
 * Run in a dedicated CONFIG_ZMK_CHORDIS_MAX_TRACKERS=2 binary. Two
 * independent HT trackers occupy the table; the third press must recover
 * deterministically instead of entering a state which later dereferences a
 * missing tracker.
 */
static void test_tracker_exhaustion_recovers(void) {
    TEST_BEGIN("tracker exhaustion flushes safely");
    static const struct chordis_hold_config long_hold = {
        .binding = {
            .behavior_dev = "hold_dummy",
            .param1 = 0xE1,
            .param2 = 0,
        },
        .tapping_term_ms = 10000,
    };

    press_char_ht(KANA_HI, 10, 0, &long_hold);
    press_char_ht(KANA_KA, 11, 1, &long_hold);
    press_char_ht(KANA_SI, 12, 2, &long_hold);

    expect_romaji("hikasi");
    CHECK(!chordis_is_hold_active(), "overflow recovery must clear hold state");
    CHECK(!mock_fire_pending_timer(), "overflow recovery must cancel pending timers");
    TEST_END();
}

static void test_thumb_tracker_exhaustion_recovers(void) {
    TEST_BEGIN("thumb tracker exhaustion flushes and tracks incoming thumb");

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_thumb(CHORDIS_SHIFT_1, 31, 1); /* emits unused SHIFT_0 tap */
    press_thumb(CHORDIS_SHIFT_2, 32, 2); /* overflow flushes active SHIFT_1 tap */

    CHECK(mock_event_count == 4,
          "expected prior thumb tap on 2nd press and flushed active tap on overflow");
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[2].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[3].kind == MOCK_EVT_BINDING_RELEASE,
          "recovered thumb taps must have matched press/release");

    release_thumb(CHORDIS_SHIFT_2, 32, 10);
    CHECK(mock_event_count == 6,
          "incoming thumb must remain tracked and emit its own tap");
    CHECK(mock_event_log[4].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[5].kind == MOCK_EVT_BINDING_RELEASE,
          "incoming thumb tap must have a matched press/release");
    CHECK(!mock_fire_pending_timer(),
          "thumb overflow recovery must leave no stale timer");
    TEST_END();
}

static void test_suppressed_thumb_releases_cannot_evict_tracked_off(void) {
    TEST_BEGIN("retry: suppressed thumb releases cannot evict tracked OFF");

    static const struct chordis_hold_config hold_200 = {
        .binding = {
            .behavior_dev = "hold_dummy",
            .param1 = 0xCAFE0200,
        },
        .tapping_term_ms = 200,
    };
    press_char_ht(KANA_KA, 10, 0, &hold_200);

    struct zmk_behavior_binding external = {
        .behavior_dev = "external_dummy",
        .param1 = 0xDEAD,
    };
    struct zmk_behavior_binding_event external_event = {
        .position = 50,
        .timestamp = 0,
    };
    mock_binding_release_error = -5;
    CHECK(chordis_binding_release_or_defer(&external, external_event) < 0,
          "external release failure must enter retry state");

    /* With MAX_TRACKERS=2, the deferred queue has four entries. These presses
     * are all suppressed by the pending release, so their matching OFF events
     * must not consume any of those entries. */
    for (uint32_t position = 30; position < 34; position++) {
        int64_t timestamp = (int64_t)(position - 29);
        press_thumb(CHORDIS_SHIFT_0, position, timestamp);
        release_thumb(CHORDIS_SHIFT_0, position, timestamp);
    }

    release_char(10, 5);

    mock_binding_release_error = 0;
    mock_advance_time(10);
    mock_advance_time(250);

    CHECK(!chordis_binding_release_pending(),
          "external release retry must complete");
    CHECK(!chordis_is_hold_active(),
          "the tracked physical OFF must prevent a false HOLD");
    CHECK(mock_event_count == 5 &&
              mock_event_log[0].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[0].value == 0xDEAD,
          "retry release must precede the recovered tap");
    CHECK(expect_romaji_at(1, "ka") == mock_event_count,
          "the original hold-tap key must resolve as kana");
    TEST_END();
}

static void test_passthrough_state_reference_count(void) {
    TEST_BEGIN("passthrough state uses a safe reference count");

    CHECK(!chordis_is_passthrough_behavior_active(), "initial state should be inactive");
    CHECK(!chordis_should_passthrough(), "initial common predicate should be inactive");
    chordis_passthrough_state_acquire();
    chordis_passthrough_state_acquire();
    CHECK(chordis_is_passthrough_behavior_active(), "acquired state should be active");
    CHECK(chordis_should_passthrough(), "owned state should activate common predicate");
    chordis_passthrough_state_release();
    CHECK(chordis_is_passthrough_behavior_active(), "one active owner should remain");
    chordis_passthrough_state_release();
    CHECK(!chordis_is_passthrough_behavior_active(), "balanced release should deactivate");
    chordis_passthrough_state_release();
    CHECK(!chordis_is_passthrough_behavior_active(), "extra release must not underflow");

    mock_explicit_mods = MOD_LCTL;
    CHECK(chordis_should_passthrough(), "explicit modifier should activate common predicate");
    mock_explicit_mods = 0;
    TEST_END();
}

static void test_passthrough_word_defaults(void) {
    TEST_BEGIN("passthrough-word defaults switch IME");

    CHECK(CHORDIS_PT_WORD_DEFAULT_IME_KEYCODE == LANG2,
          "activation default must be LANG2");
    CHECK(CHORDIS_PT_WORD_DEFAULT_IME_RESTORE_KEYCODE == LANG1,
          "deactivation default must be LANG1");
    CHECK(CHORDIS_PT_WORD_DEFAULT_IME_KEYCODE != 0,
          "activation default must not silently disable IME switching");
    CHECK(CHORDIS_PT_WORD_DEFAULT_IME_RESTORE_KEYCODE != 0,
          "restore default must not silently disable IME switching");
    TEST_END();
}

/* ── Scenarios ────────────────────────────────────────────── */

/*
 * 1. Single char, no thumb, timeout fires → unshifted "si"
 */
static void test_single_char_unshifted(void) {
    TEST_BEGIN("single char unshifted (si)");
    press_char(KANA_SI, 10, 0);
    CHECK(mock_event_count == 0, "no output before timeout");
    CHECK(mock_fire_pending_timer(), "timer should have fired");
    expect_romaji("si");
    TEST_END();
}

/*
 * 2. Char pressed then released before timeout (non-combo candidate) →
 *    release does NOT trigger output; timeout still fires → unshifted "ka"
 */
static void test_char_release_before_timeout(void) {
    TEST_BEGIN("char released before timeout (ka)");
    press_char(KANA_KA, 10, 0);
    release_char(10, 50);
    CHECK(mock_event_count == 0, "no output on release (non-combo candidate)");
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_romaji("ka");
    TEST_END();
}

/*
 * 3. Char + thumb (simultaneous) with no 2nd char → timeout → shifted output.
 *    kana[1] (shift-0 face) = KANA_KA, so output "ka".
 */
static void test_char_thumb_timeout(void) {
    TEST_BEGIN("char+thumb, no 2nd char, timeout → shifted");
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(kana, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    CHECK(mock_event_count == 0, "no output yet");
    CHECK(mock_fire_pending_timer(), "timeout should fire");
    expect_romaji("ka");  /* shifted face of the key */
    TEST_END();
}

/*
 * 4. Thumb alone, no char → thumb release → tap_binding fired (binding invoke).
 */
static void test_thumb_tap_alone(void) {
    TEST_BEGIN("thumb alone → tap binding");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    CHECK(mock_event_count == 0, "no output on thumb press");
    release_thumb(CHORDIS_SHIFT_0, 30, 50);
    CHECK(mock_event_count == 2, "expected BIND_PRESS + BIND_RELEASE (got %d)", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS,   "[0] should be BIND_PRESS");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE, "[1] should be BIND_RELEASE");
    TEST_END();
}

/*
 * 5. Thumb held, then char pressed (non-combo-candidate): immediate shifted output.
 */
static void test_thumb_held_then_char(void) {
    TEST_BEGIN("thumb held → char → immediate shifted");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(kana, 10, 50);
    /* Since no combos registered, not a combo candidate → immediate output */
    expect_romaji("ka");
    TEST_END();
}

/*
 * 6. 5.4.2 partition: char1 → thumb → char2 with d1 <= d2.
 *    char1+thumb = shifted, char2 starts new CHAR_WAIT.
 *    After char2's timeout fires, char2 = unshifted.
 */
static void test_spec_542_partition_d1_le_d2(void) {
    TEST_BEGIN("5.4.2 partition d1<=d2");
    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k1, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);  /* d1 = 20 */
    press_char(KANA_TO, 11, 60);          /* d2 = 40, so d1 <= d2 → first char shifted */
    /* After char2 is buffered in CHAR_WAIT, its timeout eventually fires */
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_romaji("kato");  /* "ka" (shifted) + "to" (unshifted) */
    TEST_END();
}

/*
 * 7. 5.4.2 partition: char1 → thumb → char2 with d1 > d2.
 *    char1 unshifted, char2+thumb shifted.
 */
static void test_spec_542_partition_d1_gt_d2(void) {
    TEST_BEGIN("5.4.2 partition d1>d2");
    press_char(KANA_SI, 10, 0);           /* char1 — no shift face, will be unshifted */
    press_thumb(CHORDIS_SHIFT_0, 30, 50);  /* d1 = 50 */
    uint32_t k2[CHORDIS_KANA_SLOTS] = { KANA_TO, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k2, 11, 60);               /* d2 = 10, d1 > d2 → char2 shifted */
    expect_romaji("sika");
    TEST_END();
}

/*
 * 8. Flush during CHAR_WAIT → buffered char output as unshifted.
 */
static void test_flush_char_wait(void) {
    TEST_BEGIN("flush during CHAR_WAIT");
    press_char(KANA_SI, 10, 0);
    chordis_engine_flush(100);
    expect_romaji("si");
    TEST_END();
}

/*
 * 9. Flush during THUMB_HELD (no char used) → thumb tap binding fired.
 */
static void test_flush_thumb_held_unused(void) {
    TEST_BEGIN("flush during THUMB_HELD (unused)");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    chordis_engine_flush(100);
    CHECK(mock_event_count == 2, "expected 2 events (BIND press+release)");
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS,   "[0] BIND_PRESS");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE, "[1] BIND_RELEASE");
    TEST_END();
}

/*
 * 10. Thumb released after char was output (thumb_used=true) → no tap binding.
 */
static void test_thumb_release_after_use(void) {
    TEST_BEGIN("thumb release after use → no tap binding");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(kana, 10, 50);  /* shifted "ka" output */
    int count_before = mock_event_count;
    release_thumb(CHORDIS_SHIFT_0, 30, 100);
    CHECK(mock_event_count == count_before, "no events added on thumb release (thumb_used)");
    TEST_END();
}

/*
 * 11. Releasing a non-active thumb must not clear the active thumb's
 *     physical-held state during a live thumb episode (spec 5.7).
 */
static void test_non_active_thumb_release_preserves_active_thumb(void) {
    TEST_BEGIN("non-active thumb release preserves active thumb");
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(kana, 10, 5);                   /* SHIFT_0 used -> "ka" */
    press_thumb(CHORDIS_SHIFT_1, 31, 10);      /* switches active to SHIFT_1 (no tap for used SHIFT_0) */
    release_thumb(CHORDIS_SHIFT_0, 30, 20);    /* non-active release must not clear active SHIFT_1 */

    press_kana(kana, 11, 30);                  /* active is SHIFT_1 -> "to" */
    expect_romaji("kato");
    release_thumb(CHORDIS_SHIFT_1, 31, 40);
    TEST_END();
}

/*
 * Multi-thumb overlap (continuous, spec 5.7): pressing a second thumb while
 * the first is already used switches active shift to the newer thumb; if the
 * second thumb is released without shifting a char, it emits its tap and
 * restores the still-held first thumb (preserving its used=true state) so
 * continuous shift can resume without extra taps.
 */
static void test_overlap_promote_newest_on_active_release(void) {
    TEST_BEGIN("overlap (continuous): last-pressed active, mid-hold tap, and resume");
    /* Distinct faces: unshifted, SHIFT_0 = KANA_KA, SHIFT_1 = KANA_TO */
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(kana, 10, 10);                /* SHIFT_0 -> "ka" (SHIFT_0 used=true) */
    press_thumb(CHORDIS_SHIFT_1, 31, 20);    /* active switches to SHIFT_1 (used=false) */
    release_thumb(CHORDIS_SHIFT_1, 31, 30);  /* unused SHIFT_1 taps; SHIFT_0 resumes active */
    press_kana(kana, 11, 40);                /* resumed SHIFT_0 -> "ka" */
    release_thumb(CHORDIS_SHIFT_0, 30, 50);  /* SHIFT_0 already used -> no tap */

    int off = expect_romaji_at(0, "ka");
    CHECK(off + 2 <= mock_event_count &&
          mock_event_log[off].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[off + 1].kind == MOCK_EVT_BINDING_RELEASE,
          "expected mid-hold Space tap from SHIFT_1");
    off = expect_romaji_at(off + 2, "ka");
    CHECK(off == mock_event_count, "expected no trailing tap on SHIFT_0 release");
    TEST_END();
}

static void test_overlap_same_side_positions_are_independent(void) {
    TEST_BEGIN("overlap: two physical thumbs on the same side remain independent");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE
    };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(kana, 10, 5);                 /* SHIFT_0(30) used -> "ka" */
    press_thumb(CHORDIS_SHIFT_0, 31, 10);    /* SHIFT_0(31) becomes active */
    release_thumb(CHORDIS_SHIFT_0, 30, 20);  /* releasing pos 30 leaves pos 31 active */
    press_kana(kana, 11, 30);                /* SHIFT_0(31) used -> "ka" */
    expect_romaji("kaka");
    int count_before = mock_event_count;
    release_thumb(CHORDIS_SHIFT_0, 31, 40);  /* pos 31 used -> no tap */
    CHECK(mock_event_count == count_before, "no tap on used second thumb release");
    TEST_END();
}

/*
 * Multi-thumb overlap (spec 5.7): rolling two unused thumbs (e.g. Left Space
 * then Right Space) emits the first thumb's tap on the second press and the
 * second thumb's tap on its release, preserving both taps in order.
 */
static void test_overlap_tap_on_last_release(void) {
    TEST_BEGIN("overlap: rolling two unused thumbs emits both taps in order");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_thumb(CHORDIS_SHIFT_1, 31, 10);    /* unused SHIFT_0 taps immediately */
    CHECK(mock_event_count == 2, "expected first thumb tap on second thumb press");
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS,   "[0] BIND_PRESS");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE, "[1] BIND_RELEASE");
    release_thumb(CHORDIS_SHIFT_0, 30, 20);  /* already tapped -> silent */
    CHECK(mock_event_count == 2, "no duplicate tap on first thumb release");
    release_thumb(CHORDIS_SHIFT_1, 31, 30);  /* unused SHIFT_1 -> second tap */
    CHECK(mock_event_count == 4, "expected second thumb tap on release");
    CHECK(mock_event_log[2].kind == MOCK_EVT_BINDING_PRESS,   "[2] BIND_PRESS");
    CHECK(mock_event_log[3].kind == MOCK_EVT_BINDING_RELEASE, "[3] BIND_RELEASE");
    TEST_END();
}

/*
 * Multi-thumb overlap (spec 5.7): per-thumb used tracking means a used first
 * thumb does not suppress a newly pressed second thumb's standalone tap.
 */
static void test_overlap_promotion_inherits_used_state(void) {
    TEST_BEGIN("overlap: per-thumb used state allows second thumb tap after first shifted");
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(kana, 10, 10);               /* shifted "ka", SHIFT_0 used=true */
    int n = mock_event_count;                /* "ka" = 4 HID events */

    press_thumb(CHORDIS_SHIFT_1, 31, 20);    /* active switches to SHIFT_1 (used=false) */
    release_thumb(CHORDIS_SHIFT_0, 30, 30);  /* used SHIFT_0 releases silently */
    CHECK(mock_event_count == n, "no tap on used first thumb release (had %d, now %d)",
          n, mock_event_count);
    release_thumb(CHORDIS_SHIFT_1, 31, 40);  /* unused SHIFT_1 releases -> tap fires */
    CHECK(mock_event_count == n + 2, "expected tap for unused second thumb (had %d, now %d)",
          n, mock_event_count);
    CHECK(mock_event_log[n].kind == MOCK_EVT_BINDING_PRESS,   "[n] BIND_PRESS");
    CHECK(mock_event_log[n + 1].kind == MOCK_EVT_BINDING_RELEASE, "[n+1] BIND_RELEASE");
    TEST_END();
}

/*
 * CHAR_THUMB_WAIT + 2nd thumb (spec 5.7): pressing a second thumb while
 * char+thumb are buffered commits the buffered char using the frozen first
 * thumb's side and switches active shift to the second thumb.
 */
static void test_buffered_char_thumb_wait_stable_across_promotion(void) {
    TEST_BEGIN("CHAR_THUMB_WAIT: 2nd thumb commits frozen side and activates new thumb");
    /* SHIFT_0 face = KANA_KA ("ka"), SHIFT_1 face = KANA_TO ("to") */
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_kana(kana, 10, 0);                 /* CHAR_WAIT */
    press_thumb(CHORDIS_SHIFT_0, 30, 20);    /* enter CHAR_THUMB_WAIT with buffered=SHIFT_0 */
    press_thumb(CHORDIS_SHIFT_1, 31, 30);    /* commits "ka" with SHIFT_0, activates SHIFT_1 */
    expect_romaji("ka");
    release_thumb(CHORDIS_SHIFT_0, 30, 40);  /* used SHIFT_0 releases silently */
    press_kana(kana, 11, 50);                /* active SHIFT_1 -> "to" */
    expect_romaji("kato");
    release_thumb(CHORDIS_SHIFT_1, 31, 60);  /* used SHIFT_1 releases silently */
    expect_romaji("kato");
    TEST_END();
}

/*
 * Buffered-state stability (CHAR_THUMB_WAIT) via thumb release: releasing
 * the buffered thumb commits the buffered char using its frozen side.
 */
static void test_buffered_char_thumb_wait_release_active_with_replacement(void) {
    TEST_BEGIN("CHAR_THUMB_WAIT: buffered thumb release commits frozen side");
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_kana(kana, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);    /* CHAR_THUMB_WAIT, buffered=SHIFT_0 */
    press_thumb(CHORDIS_SHIFT_1, 31, 30);    /* commits SHIFT_0 "ka", activates SHIFT_1 */
    release_thumb(CHORDIS_SHIFT_0, 30, 40);  /* SHIFT_0 already used -> silent */
    expect_romaji("ka");
    /* Subsequent char uses the newly active SHIFT_1 face. */
    press_kana(kana, 11, 50);
    expect_romaji("kato");
    TEST_END();
}

/*
 * CHAR_THUMB_WAIT d1<=d2 path returns to CHAR_WAIT while the thumb is still
 * physically held. buffered_thumb_side must be cleared so the NEXT thumb
 * press starts a fresh interaction. This is a state-only invariant; we
 * exercise it by confirming that after the path completes, a fresh thumb
 * can pair with the new CHAR_WAIT without surprises.
 */
static void test_char_thumb_wait_d1_le_d2_clears_buffered(void) {
    TEST_BEGIN("CHAR_THUMB_WAIT d1<=d2 return to CHAR_WAIT clears buffered side");
    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k1, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);    /* d1=20, CHAR_THUMB_WAIT */
    press_char(KANA_TO, 11, 60);            /* d2=40, d1<=d2 → char1 shifted, CHAR_WAIT */
    /* char1 was emitted as SHIFT_0 face = "ka". char2 buffered as plain. */
    CHECK(mock_fire_pending_timer(), "char2 timeout should fire");
    expect_romaji("kato");
    TEST_END();
}

/*
 * The watchdog is the recovery boundary for a dropped thumb release. It must
 * expire every remembered held thumb so later characters are not shifted
 * forever. A fresh physical press starts a new shift episode.
 */
static void test_watchdog_expires_stale_held_thumbs(void) {
    TEST_BEGIN("watchdog expires stale held thumbs");
    uint32_t kana[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_KA, KANA_TO, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_thumb(CHORDIS_SHIFT_1, 31, 10);    /* emits unused SHIFT_0 tap, activates SHIFT_1 */
    int before_watchdog = mock_event_count;
    CHECK(before_watchdog == 2, "expected SHIFT_0 tap on SHIFT_1 press");
    CHECK(mock_fire_pending_timer(), "watchdog should fire");
    CHECK(mock_event_count == before_watchdog, "watchdog silent");

    press_kana(kana, 10, 30);
    CHECK(mock_event_count == before_watchdog, "stale thumb must not shift the next key");
    CHECK(mock_fire_pending_timer(), "unshifted char timeout should fire");
    int off = expect_romaji_at(before_watchdog, "si");
    CHECK(off == mock_event_count, "expected unshifted si after watchdog");

    /* Late releases for the expired episode are harmless and must not tap. */
    int before_release = mock_event_count;
    release_thumb(CHORDIS_SHIFT_0, 30, 40);
    release_thumb(CHORDIS_SHIFT_1, 31, 50);
    CHECK(mock_event_count == before_release, "expired thumb releases must be silent");

    press_thumb(CHORDIS_SHIFT_1, 31, 60);
    press_kana(kana, 11, 70);
    off = expect_romaji_at(before_watchdog, "sito");
    CHECK(off == mock_event_count, "expected fresh SHIFT_1 shift after recovery");
    TEST_END();
}

static void test_stale_watchdog_does_not_expire_new_thumb_episode(void) {
    TEST_BEGIN("stale watchdog cannot expire a new thumb episode");
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    struct k_work_delayable *stale = find_active_timer_due_at(5000);
    CHECK(stale != NULL, "first watchdog timer should be scheduled");

    release_thumb(CHORDIS_SHIFT_0, 30, 10);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);

    /* Model a callback that was already RUNNING and waiting for the engine
     * lock when the first episode was canceled. */
    mock_set_time(30);
    stale->handler((struct k_work *)stale);

    press_char_with_shift(KANA_KA, KANA_GA, 10, 40);
    int off = expect_romaji_at(2, "ga");
    CHECK(off == mock_event_count,
          "new thumb must remain active after stale watchdog callback");
    release_thumb(CHORDIS_SHIFT_0, 30, 50);
    TEST_END();
}

/*
 * 11. 5.5.2 sequential typing detection: very short overlap → sequential.
 *     char pressed long, thumb just tapped briefly → unshifted, thumb enters THUMB_HELD.
 *     Then flush to observe thumb_used=false → tap binding.
 */
static void test_spec_552_sequential_short_overlap(void) {
    TEST_BEGIN("5.5.2 sequential (short overlap)");
    press_char(KANA_SI, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 100);  /* t1 = 100 */
    release_char(10, 105);                 /* t2 = 5 — below min_overlap (20) → sequential */
    /* Expect unshifted "si" output */
    expect_romaji("si");
    TEST_END();
}

/* ── Combo scenarios ─────────────────────────────────────── *
 * These require a char combo to be registered first. Combos are registered
 * once in main() before any test runs, so is_combo_candidate() returns true
 * for participating kana IDs across all tests. This changes some earlier
 * behavior (combo candidates use release-driven output) — tests that care
 * must use non-combo-candidate kana for their inputs.
 *
 * Registered for tests: KANA_SI + KANA_YO → KANA_SYO (fictional yō-on)
 */
static void register_test_combos(void) {
    /* We use fictional combos with non-overlapping kana to avoid polluting
     * other tests. KANA_HI + KANA_YU → KANA_HYU (a real yō-on mapping). */
    chordis_register_char_combo(KANA_HI, KANA_YU, KANA_HYU);
    /* Chain combo: HYU + DAKUTEN → BYU (びゅ). Used by D-3b to verify
     * 3-key chain resolves while one of the participants is HT-UNDECIDED. */
    chordis_register_char_combo(KANA_HYU, KANA_DAKUTEN, KANA_BYU);
    /* Kogaki combos: KOGAKI + vowel/ya/yu/yo/tu/wa → small kana */
    chordis_register_char_combo(KANA_KOGAKI, KANA_YO, KANA_SMALL_YO);
    chordis_register_char_combo(KANA_KOGAKI, KANA_A,  KANA_SMALL_A);
    chordis_register_char_combo(KANA_KOGAKI, KANA_TU, KANA_SMALL_TU);
}

/*
 * 12. Char + char combo, released → combo kana output.
 *     Press HI, press YU, release YU → combo resolves as HYU ("hyu").
 */
static void test_char_combo_basic(void) {
    TEST_BEGIN("char combo: hi+yu → hyu");
    press_char(KANA_HI, 10, 0);
    press_char(KANA_YU, 11, 30);
    release_char(11, 60);
    /* Combo resolution on release — should output "hyu" */
    expect_romaji("hyu");
    release_char(10, 80);
    TEST_END();
}

/* When every member of an established combo is inside the postfix window,
 * the thumb claims the combo as one indivisible character candidate. */
static void test_pending_combo_wholly_inside_postfix_window(void) {
    TEST_BEGIN("postfix thumb claims whole pending combo inside window");
    press_char(KANA_HI, 10, 20);
    press_char(KANA_YU, 11, 50);
    press_thumb(CHORDIS_SHIFT_0, 30, 100);

    expect_romaji("hyu");

    release_char(10, 110);
    release_char(11, 120);
    release_thumb(CHORDIS_SHIFT_0, 30, 130);
    TEST_END();
}

/* If only the newer member is inside the postfix window, the thumb's
 * temporal overlap wins: dissolve the combo, commit the older member
 * standalone, and shift the newer member. */
static void test_pending_combo_partially_inside_postfix_window(void) {
    TEST_BEGIN("postfix thumb splits pending combo at window boundary");
    uint32_t later[CHORDIS_KANA_SLOTS] = {
        KANA_YU, KANA_YO, KANA_NONE, KANA_NONE, KANA_NONE
    };

    press_char(KANA_HI, 10, 0);
    press_kana(later, 11, 50);
    press_thumb(CHORDIS_SHIFT_0, 30, 120);

    int next = expect_romaji_at(0, "hi");
    CHECK(next == mock_event_count,
          "newer combo member must remain buffered with the thumb");

    release_thumb(CHORDIS_SHIFT_0, 30, 130);
    release_char(10, 140);
    release_char(11, 150);
    expect_romaji("hiyo");
    TEST_END();
}

/* If every combo member is outside the postfix window, the already-fixed
 * character combo resolves unshifted and the thumb begins a fresh episode. */
static void test_pending_combo_wholly_outside_postfix_window(void) {
    TEST_BEGIN("late postfix thumb preserves pending combo unshifted");
    press_char(KANA_HI, 10, 0);
    press_char(KANA_YU, 11, 50);
    press_thumb(CHORDIS_SHIFT_0, 30, 200);

    expect_romaji("hyu");

    release_char(10, 210);
    release_char(11, 220);
    release_thumb(CHORDIS_SHIFT_0, 30, 230);
    TEST_END();
}

/*
 * 13. Combo candidate alone (HI), then timeout → unshifted "hi".
 *     Combo candidates use release-driven output when combos registered,
 *     so we release to trigger the output path.
 */
static void test_combo_candidate_alone(void) {
    TEST_BEGIN("combo candidate alone → unshifted on release");
    press_char(KANA_HI, 10, 0);
    release_char(10, 50);
    /* Release of a combo candidate in CHAR_WAIT triggers immediate unshifted */
    expect_romaji("hi");
    TEST_END();
}

/*
 * A held combo candidate has a finite acceptance window. Once
 * combo-timeout-ms expires it commits as a standalone character; its later
 * release must not emit it again.
 */
static void test_combo_candidate_timeout_while_held(void) {
    TEST_BEGIN("combo candidate held past combo timeout → standalone");
    press_char(KANA_HI, 10, 0);
    CHECK(mock_fire_pending_timer(), "combo timeout should fire");
    expect_romaji("hi");
    int count_before_release = mock_event_count;
    release_char(10, 400);
    CHECK(mock_event_count == count_before_release,
          "release after combo timeout must be silent");
    TEST_END();
}

/*
 * The same finite window applies while a thumb shift is active. Expiry emits
 * the frozen shifted face and leaves the thumb active for later characters.
 */
static void test_shifted_combo_candidate_timeout_while_held(void) {
    TEST_BEGIN("shifted combo candidate held past combo timeout → shifted standalone");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_HI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE
    };
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(kana, 10, 10);
    CHECK(mock_fire_pending_timer(), "shifted combo timeout should fire");
    expect_romaji("ka");
    int count_before_release = mock_event_count;
    release_char(10, 400);
    CHECK(mock_event_count == count_before_release,
          "shifted release after combo timeout must be silent");
    TEST_END();
}

/*
 * 14. Two combo candidates that don't form a combo → both unshifted.
 *     HI + KA (KA not registered as combo partner) → no combo match.
 *     At release of first key, combo_pending is resolved — since no
 *     combo exists, both are output separately.
 */
static void test_combo_no_match(void) {
    TEST_BEGIN("combo candidates, no match → separate output");
    press_char(KANA_HI, 10, 0);
    press_char(KANA_KA, 11, 30);  /* KA is not a combo candidate — no pending */
    /* HI is buffered, KA arrives. Engine sees KA is not a combo candidate.
     * Actually the path: in CHAR_WAIT, press_char enters combo lookup.
     * lookup_any_combo(HI, KA) = NONE. has_potential_chain also false.
     * → flush HI as unshifted, buffer KA. */
    /* After second press, HI should have been flushed. */
    /* First char (HI) is now output as unshifted. KA is in CHAR_WAIT. */
    release_char(11, 60);   /* KA is not combo candidate, release doesn't output */
    CHECK(mock_fire_pending_timer(), "timer should fire for KA");
    expect_romaji("hika");
    TEST_END();
}

/* ── Hold-tap scenarios ──────────────────────────────────── */

/* A distinguishable binding for hold action — verified by binding events
 * in the mock log. param1 is opaque to the engine; tests just check that
 * BIND_PRESS / BIND_RELEASE with this value appear at the right times. */
#define HOLD_BINDING_PARAM 0xCAFE0001

/* Base-layer binding param used by D-1.5 passthrough tests. */
#define BASE_BINDING_PARAM 0xBA5E0001

static const struct chordis_hold_config hold_lshft_200 = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms = 200,
    .quick_tap_ms    = 0,
};

static const struct chordis_hold_config hold_lshft_1000_quick_5000 = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms = 1000,
    .quick_tap_ms    = 5000,
};

static void test_postfix_thumb_selects_newest_tracker_and_keeps_identity(void) {
    TEST_BEGIN("postfix thumb selects newest tracker and ignores sidecar release");
    uint32_t older[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t newer[CHORDIS_KANA_SLOTS] = {
        KANA_SI, KANA_ZI, KANA_NONE, KANA_NONE, KANA_NONE
    };

    press_kana_ht(older, 10, 0, &hold_lshft_200);
    press_kana_ht(newer, 11, 10, &hold_lshft_200);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);

    /* The older HT is an unrelated sidecar. Releasing it must not replace
     * the newer tracker captured by CHAR_THUMB_WAIT. */
    release_char(10, 30);
    release_thumb(CHORDIS_SHIFT_0, 30, 40);
    release_char(11, 50);

    expect_romaji("kazi");
    CHECK(!chordis_is_hold_active(), "both HT trackers must resolve as taps");
    TEST_END();
}

static void test_postfix_timeout_uses_captured_newest_tracker(void) {
    TEST_BEGIN("postfix timeout resolves captured newest tracker");
    uint32_t older[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t newer[CHORDIS_KANA_SLOTS] = {
        KANA_SI, KANA_ZI, KANA_NONE, KANA_NONE, KANA_NONE
    };

    press_kana_ht(older, 10, 0, &hold_lshft_200);
    press_kana_ht(newer, 11, 10, &hold_lshft_200);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);

    CHECK(mock_fire_pending_timer(), "simultaneous timeout should fire");
    release_char(10, 130);
    release_char(11, 140);
    release_thumb(CHORDIS_SHIFT_0, 30, 150);

    expect_romaji("zika");
    TEST_END();
}

static void test_thumb_char_wait_ignores_unrelated_ht_release(void) {
    TEST_BEGIN("THUMB_CHAR_WAIT ignores unrelated HT sidecar release");
    uint32_t buffered[CHORDIS_KANA_SLOTS] = {
        KANA_HI, KANA_ZI, KANA_NONE, KANA_NONE, KANA_NONE
    };

    /* Resolve HI+YU with the thumb while leaving an older KA HT sidecar. */
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    press_char_ht(KANA_HI, 11, 5, &hold_lshft_200);
    press_char(KANA_YU, 12, 10);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    release_char(11, 21);
    release_char(12, 22);

    /* The new HI is the buffered combo candidate. Releasing the older KA
     * sidecar must leave this THUMB_CHAR_WAIT interaction intact. */
    press_kana(buffered, 13, 30);
    release_char(10, 40);
    release_char(13, 50);
    release_thumb(CHORDIS_SHIFT_0, 30, 60);

    expect_romaji("hyukazi");
    TEST_END();
}

static void test_held_thumb_remains_logically_active_after_char_timeout(void) {
    TEST_BEGIN("held thumb remains active after CHAR_WAIT timeout");
    uint32_t first[CHORDIS_KANA_SLOTS] = {
        KANA_SI, KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t candidate[CHORDIS_KANA_SLOTS] = {
        KANA_HI, KANA_BI, KANA_NONE, KANA_NONE, KANA_NONE
    };

    press_kana(first, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    press_char(KANA_TO, 11, 60); /* d1 <= d2: TO continues in CHAR_WAIT */
    CHECK(mock_fire_pending_timer(), "TO timeout should fire");
    int before_candidate = mock_event_count;

    press_kana(candidate, 12, 170);
    CHECK(mock_event_count == before_candidate,
          "combo candidate must wait while the thumb remains held");
    press_char(KANA_YU, 13, 180);
    release_char(12, 190);
    release_char(13, 200);
    release_thumb(CHORDIS_SHIFT_0, 30, 210);

    expect_romaji("katohyu");
    TEST_END();
}

/* HT-aware press helper that also provides a shifted face. */
static void press_char_ht_shift(uint32_t k0, uint32_t kshift0, uint32_t position,
                                int64_t ts, const struct chordis_hold_config *hold) {
    uint32_t kana[CHORDIS_KANA_SLOTS] = { k0, kshift0, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana_ht(kana, position, ts, hold);
}

/*
 * 15. Hold-tap key tapped (released before tapping_term) → kana output, no hold.
 *     Per spec §5.2.3, a non-combo HT key remains in CHAR_WAIT for the
 *     remaining timeout_ms window to accept a Postfix thumb shift, then emits
 *     unshifted on timeout.
 */
static void test_holdtap_tap(void) {
    TEST_BEGIN("hold-tap: tap (release < tapping_term) → kana + Postfix window");
    /* Use KANA_KA which is not a combo candidate. */
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    release_char(10, 50);
    CHECK(mock_event_count == 0, "non-combo HT waits remaining timeout_ms for Postfix");
    CHECK(!chordis_is_hold_active(), "no hold active after tap");
    mock_advance_time(100);
    expect_romaji("ka");
    CHECK(mock_event_count == 4, "expected 4 events (k+a press/release), got %d", mock_event_count);

    /* Non-combo HT released early still accepts Postfix thumb within timeout_ms. */
    mock_reset();
    press_char_ht_shift(KANA_KA, KANA_GA, 10, 200, &hold_lshft_200);
    release_char(10, 240);
    press_thumb(CHORDIS_SHIFT_0, 30, 270);
    release_thumb(CHORDIS_SHIFT_0, 30, 310);
    expect_romaji("ga");
    CHECK(!chordis_is_hold_active(), "no hold active after Postfix tap");
    TEST_END();
}

/*
 * 16. Hold-tap key held past tapping_term → tapping_term_timer fires →
 *     hold_binding press; release → hold_binding release; no kana.
 */
static void test_holdtap_hold(void) {
    TEST_BEGIN("hold-tap: hold past tapping_term → mod activates");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);

    /* Fire char_timeout (delay 100). It should extend (hold in flight). */
    CHECK(mock_fire_pending_timer(), "char_timeout should fire");
    CHECK(mock_event_count == 0, "no output yet (extended)");

    /* Fire tapping_term_timer (delay 200). Should resolve to TRK_HOLD and
     * invoke hold_binding press. */
    CHECK(mock_fire_pending_timer(), "tapping_term_timer should fire");
    CHECK(mock_event_count == 1, "expected 1 event (BIND_PRESS), got %d", mock_event_count);
    CHECK(mock_event_log[0].kind  == MOCK_EVT_BINDING_PRESS, "[0] BIND_PRESS");
    CHECK(mock_event_log[0].value == HOLD_BINDING_PARAM,     "[0] hold binding");

    /* Verify is_hold_active returns true while held */
    CHECK(chordis_is_hold_active(), "hold should be active");
    CHECK(chordis_should_passthrough(),
          "engine-owned hold should activate the common passthrough predicate");

    /* Now release the key — should fire hold_binding release. */
    release_char(10, 500);
    CHECK(mock_event_count == 2, "expected 2 events after release, got %d", mock_event_count);
    CHECK(mock_event_log[1].kind  == MOCK_EVT_BINDING_RELEASE, "[1] BIND_RELEASE");
    CHECK(mock_event_log[1].value == HOLD_BINDING_PARAM,       "[1] hold binding");

    CHECK(!chordis_is_hold_active(), "hold should be cleared after release");
    TEST_END();
}

/*
 * 17. Hold-tap on a combo-candidate key, held past tapping_term → mod fires.
 *     This verifies hold-tap works even when the kana is also a combo candidate
 *     (the timeout extension path covers both reasons).
 */
static void test_holdtap_combo_candidate_hold(void) {
    TEST_BEGIN("hold-tap on combo-candidate, held → mod activates");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);  /* HI is a combo candidate */
    for (int i = 0; i < 3 && !chordis_is_hold_active(); i++) {
        CHECK(mock_fire_pending_timer(), "timer should fire before HOLD");
    }
    CHECK(chordis_is_hold_active(), "hold should activate");
    CHECK(mock_event_count == 1, "BIND_PRESS expected");
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS, "BIND_PRESS");
    release_char(10, 500);
    CHECK(mock_event_count == 2, "BIND_RELEASE expected");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE, "BIND_RELEASE");
    TEST_END();
}

/*
 * combo-timeout-ms closes only the combo-acceptance window of an undecided
 * hold-tap key. A later would-be partner remains a separate tap, while the
 * original key can still resolve through its normal tap/hold deadline.
 */
static void test_holdtap_combo_window_expires_independently(void) {
    static const struct chordis_hold_config hold_lshft_500 = {
        .binding = { .behavior_dev = "hold_dummy",
                     .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
        .tapping_term_ms = 500,
    };
    TEST_BEGIN("hold-tap combo window expires independently");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_500);
    CHECK(mock_fire_pending_timer(), "combo timeout should fire before tapping term");
    CHECK(mock_event_count == 0, "combo expiry must not force tap or hold");
    CHECK(!chordis_is_hold_active(), "hold remains undecided");

    press_char(KANA_YU, 11, 350);
    release_char(11, 360);
    release_char(10, 400);
    /* Combo window expired at 300ms so HI and YU must NOT form "hyu". */
    expect_romaji("yuhi");
    CHECK(!chordis_is_hold_active(), "release before tapping term remains tap");
    TEST_END();
}

/*
 * 20. HT released before combo partner → combo resolves immediately.
 */
static void test_holdtap_combo_partner_ht_first(void) {
    TEST_BEGIN("D-1: HT released first → combo immediate");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    press_char(KANA_YU, 11, 30);
    release_char(10, 70);  /* gap=30 <= overlap=40 → simultaneous combo immediate */
    expect_romaji("hyu");
    CHECK(!chordis_is_hold_active(), "no hold activated");
    release_char(11, 90);  /* clean-up release on plain (already freed) */
    TEST_END();
}

/* Second hold config with a distinct binding param so multi-mod tests can
 * verify that BOTH HTs were resolved (not just one twice). */
#define HOLD_BINDING_PARAM_2 0xCAFE0002

static const struct chordis_hold_config hold_lctl_200 = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM_2, .param2 = 0 },
    .tapping_term_ms = 200,
    .quick_tap_ms    = 0,
};

static void test_holdtap_multi_mod_both_tap(void) {
    TEST_BEGIN("D-2: two HT, both tapped → both kana, no mod");
    press_char_ht(KANA_HI, 10, 0,  &hold_lshft_200);
    press_char_ht(KANA_KA, 11, 5,  &hold_lctl_200);
    release_char(10, 30);  /* HI (combo cand) released first → immediate tap */
    release_char(11, 50);  /* KA (non-combo) released → waits remaining timeout_ms */
    mock_advance_time(110);
    expect_romaji("hika");
    CHECK(!chordis_is_hold_active(), "no hold");
    TEST_END();
}

/* A pending combo must retain the identity of its two participants when an
 * unrelated HT sidecar is also tracked. Releasing the combo HT first resolves
 * HI+YU and preserves KA for its own later tap. */
static void test_holdtap_multi_mod_combo_pair_identity(void) {
    TEST_BEGIN("regression: combo pair identity survives unrelated HT sidecar");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    press_char_ht(KANA_KA, 11, 5, &hold_lctl_200);
    press_char(KANA_YU, 12, 10);

    release_char(10, 50);
    expect_romaji("hyu");

    release_char(11, 60);
    mock_advance_time(110);
    expect_romaji("hyuka");

    release_char(12, 120);
    CHECK(!chordis_is_hold_active(), "no hold should remain");
    TEST_END();
}

/* A negative hold press result suppresses that HT episode and restores a
 * usable state instead of advertising a hold which never reached HID. */
static void test_holdtap_press_failure_recovers(void) {
    TEST_BEGIN("regression: failed hold press is suppressed and recovers");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    mock_binding_press_error = -5;
    mock_advance_time(200);
    CHECK(mock_event_count == 0, "failed hold press must emit nothing");
    CHECK(!chordis_is_hold_active(), "failed hold must not become active");

    mock_binding_press_error = 0;
    release_char(10, 250);
    press_char(KANA_KA, 11, 300);
    release_char(11, 320);
    CHECK(mock_fire_pending_timer(), "normal input should still resolve");
    expect_romaji("ka");
    TEST_END();
}

/*
 * Globals (cdis_config fallback chain):
 */
static const struct chordis_hold_config hold_lshft_inherit = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms = 0,  /* inherit */
    .quick_tap_ms    = 0,  /* inherit */
};

/* Per-key inherits → uses default_tapping_term_ms (150). */
static void test_holdtap_globals_inherit_tapping_term(void) {
    TEST_BEGIN("globals: per-key tt=0 → inherits default_tapping_term_ms");
    chordis_engine_set_globals(150, CHORDIS_KEEP, CHORDIS_KEEP);
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_inherit);
    CHECK(mock_fire_pending_timer(), "char_timeout should fire first");
    CHECK(!chordis_is_hold_active(), "no hold before inherited tapping term");
    CHECK(mock_fire_pending_timer(), "inherited tapping_term timer should fire");
    CHECK(chordis_is_hold_active(), "HOLD active via inherited 150ms tapping term");
    release_char(10, 300);
    TEST_END();
}

/* With no DT-provided global override, the engine fallback remains 200ms. */
static void test_holdtap_globals_fallback_tapping_term_200(void) {
    TEST_BEGIN("globals: fallback default_tapping_term_ms is 200");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_inherit);
    CHECK(mock_fire_pending_timer(), "char_timeout should fire first");
    CHECK(!chordis_is_hold_active(), "no hold before fallback tapping term");
    CHECK(mock_fire_pending_timer(), "fallback tapping_term timer should fire");
    CHECK(chordis_is_hold_active(), "HOLD active via fallback 200ms tapping term");
    release_char(10, 300);
    TEST_END();
}

/* Per-key explicit value > 0 → wins over global. */
static void test_holdtap_globals_per_key_overrides(void) {
    TEST_BEGIN("globals: per-key tt explicit overrides global");
    chordis_engine_set_globals(50 /* short global */, CHORDIS_KEEP, CHORDIS_KEEP);
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    CHECK(mock_fire_pending_timer(), "char_timeout should fire (extend)");
    CHECK(mock_event_count == 0, "no output yet");
    CHECK(mock_fire_pending_timer(), "tapping_term timer should fire");
    CHECK(chordis_is_hold_active(), "HOLD active (per-key 200 won)");
    release_char(10, 300);
    TEST_END();
}

/* Per-key quick_tap_ms = 0 inherits a non-zero global → repeat suppression
 * applies (press-timestamp based, matching ZMK standard). */
static void test_holdtap_globals_inherit_quick_tap(void) {
    TEST_BEGIN("globals: per-key qt=0 inherits default_quick_tap_ms");
    chordis_engine_set_globals(CHORDIS_KEEP, 150 /* qt window */, CHORDIS_KEEP);
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_inherit);
    release_char(10, 20);
    expect_romaji("hi");

    /* Re-press 80ms after prior press (< inherited qt=150). */
    press_char_ht(KANA_HI, 10, 80, &hold_lshft_inherit);
    for (int i = 0; i < 4 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active()) break;
    }
    CHECK(!chordis_is_hold_active(), "inherited qt must suppress hold");
    release_char(10, 350);
    TEST_END();
}

/*
 * require-prior-idle-ms: rolling-input gate.
 *
 *   When configured (>0), an HT key pressed within N ms after any key's
 *   release loses its hold capability and resolves as plain tap.
 *   Independent from the prior-plain blocker (which only fires while a
 *   plain key is still physically held).
 */

/* HT config that opts into the prior-idle gate explicitly (per-key 100). */
static const struct chordis_hold_config hold_lshft_prior_idle_100 = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms       = 200,
    .quick_tap_ms          = 0,
    .require_prior_idle_ms = 100,
};

/* Helper: press + release a non-combo char, fire its char_timeout to
 * emit, ending in IDLE with last_key_release_ts = release_ts. */
static void prior_idle_seed_release(int64_t release_ts) {
    press_char(KANA_KA, 9, 0);
    release_char(9, release_ts);
    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    expect_romaji("ka");
}

/* Press after a sufficiently long idle gap → HOLD allowed. */
static void test_holdtap_prior_idle_gap_satisfied(void) {
    TEST_BEGIN("prior-idle: gap >= window → HOLD allowed");
    prior_idle_seed_release(10);
    /* Press HT 300ms later — gap 290 ms >> 100 ms gate. */
    press_char_ht(KANA_KE, 10, 300, &hold_lshft_prior_idle_100);
    CHECK(mock_fire_pending_timer(), "char_timeout fires (extends)");
    CHECK(mock_fire_pending_timer(), "tapping_term fires");
    CHECK(chordis_is_hold_active(), "HOLD activated (gap satisfied)");
    release_char(10, 800);
    TEST_END();
}

/* Press within the gate → forced tap. */
static void test_holdtap_prior_idle_gap_violated(void) {
    TEST_BEGIN("prior-idle: gap < window → forced tap");
    prior_idle_seed_release(50);
    /* Gap 30 ms < 100 ms gate. */
    press_char_ht(KANA_KE, 10, 80, &hold_lshft_prior_idle_100);
    for (int i = 0; i < 4 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active()) break;
    }
    CHECK(!chordis_is_hold_active(), "prior-idle must suppress lone HOLD");
    release_char(10, 500);
    TEST_END();
}

/* The idle gate is based on the most recent non-modifier tap press globally,
 * including the same physical key (spec §5.9.3). */
static void test_holdtap_prior_idle_same_key_release_counts(void) {
    TEST_BEGIN("prior-idle: same-key prior tap counts (press-based)");
    press_char_ht(KANA_KE, 10, 0, &hold_lshft_prior_idle_100);
    release_char(10, 20);
    /* Gap 80 ms from press at 0 (< 100 ms gate). quick_tap_ms is 0. */
    press_char_ht(KANA_KE, 10, 80, &hold_lshft_prior_idle_100);
    expect_romaji("ke");
    for (int i = 0; i < 4 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active()) break;
    }
    CHECK(!chordis_is_hold_active(), "same-key prior tap must suppress HOLD");
    release_char(10, 500);
    TEST_END();
}

/* Per-key value (50) beats global (200) and allows HOLD at 80ms gap. */
static void test_holdtap_prior_idle_per_key_overrides(void) {
    TEST_BEGIN("prior-idle: per-key explicit value beats global");
    chordis_engine_set_require_prior_idle_global(200 /* large global */);
    static const struct chordis_hold_config hold_pi_50 = {
        .binding = { .behavior_dev = "hold_dummy",
                     .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
        .tapping_term_ms       = 200,
        .quick_tap_ms          = 0,
        .require_prior_idle_ms = 50,
    };
    prior_idle_seed_release(10);
    /* Gap 90 ms: 50 (per-key) <= 90 < 200 (global). Per-key wins → allow. */
    press_char_ht(KANA_KE, 10, 100, &hold_pi_50);
    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    CHECK(mock_fire_pending_timer(), "tapping_term fires");
    CHECK(chordis_is_hold_active(), "HOLD allowed (per-key 50 won)");
    release_char(10, 500);
    TEST_END();
}

/* Per-key 0 inherits global → forced tap when global is non-zero. */
static void test_holdtap_prior_idle_inherits_global(void) {
    TEST_BEGIN("prior-idle: per-key=0 inherits non-zero global");
    chordis_engine_set_require_prior_idle_global(150);
    prior_idle_seed_release(30);
    /* Gap 70 ms < inherited 150 ms → forced tap. */
    press_char_ht(KANA_KE, 10, 100, &hold_lshft_inherit);
    for (int i = 0; i < 4 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active()) break;
    }
    CHECK(!chordis_is_hold_active(), "inherited gate must suppress HOLD");
    release_char(10, 500);
    TEST_END();
}

/*
 * 25. Slice D-3b: 3-key chain combo while HT is undecided.
 *     HI[HT] + YU + DAKUTEN → chain (HI+YU=HYU, HYU+DAKUTEN=BYU) → "byu".
 *     Per design doc:「3 キー同時押しが実現したら mod のホールドは起こらない」
 *     The HT mod must NOT activate; the tapping_term timer must be cancelled.
 */
static void test_holdtap_chain_combo_with_ht(void) {
    TEST_BEGIN("D-3b: 3-key chain combo with HT → no mod");
    press_char_ht(KANA_HI, 10, 0,  &hold_lshft_200);
    press_char(KANA_YU,      11, 20);   /* combo_pending */
    press_char(KANA_DAKUTEN, 12, 40);   /* 3rd key → chain → BYU */
    expect_romaji("byu");
    CHECK(!chordis_is_hold_active(), "no hold should be active");
    /* tapping_term timer should have been cancelled by tracker_free.
     * Firing pending should be a no-op (no stray hold activation). */
    CHECK(!mock_fire_pending_timer(), "no stray tapping_term timer");
    CHECK(!chordis_is_hold_active(), "still no hold after time advance");
    TEST_END();
}

/*
 * 26. Slice E: thumb arrives within timeout_ms while HT-UNDECIDED →
 *     existing CHAR_THUMB_WAIT path, output shifted on thumb release.
 */
static void test_holdtap_thumb_within_timeout(void) {
    TEST_BEGIN("E: HT + thumb within timeout → shifted");
    press_char_ht_shift(KANA_KA, KANA_HI, 10, 0, &hold_lshft_200);
    press_thumb(CHORDIS_SHIFT_0, 30, 50);    /* elapsed=50 < timeout_ms=100 */
    release_thumb(CHORDIS_SHIFT_0, 30, 80);  /* commit shifted (HI face) */
    expect_romaji("hi");
    CHECK(!chordis_is_hold_active(), "no hold");
    release_char(10, 100);
    TEST_END();
}

/*
 * 27. Slice E: thumb arrives AFTER timeout_ms while HT-UNDECIDED →
 *     hold extension must NOT let CHAR_THUMB_WAIT shift the stale char.
 *     HT key flushes as unshifted; thumb starts a fresh THUMB_HELD.
 */
static void test_holdtap_thumb_after_timeout(void) {
    TEST_BEGIN("E: HT + thumb after timeout → unshifted, fresh thumb");
    press_char_ht_shift(KANA_KA, KANA_HI, 10, 0, &hold_lshft_200);
    press_thumb(CHORDIS_SHIFT_0, 30, 120);   /* elapsed=120 >= timeout_ms=100 */
    /* KA should be flushed as unshifted "ka" immediately */
    expect_romaji("ka");
    CHECK(!chordis_is_hold_active(), "no hold (HT was tap-flushed)");
    /* HT physical release is now a no-op (tracker freed). */
    release_char(10, 130);
    /* Thumb release alone (no char arrived) → thumb tap binding fires */
    release_thumb(CHORDIS_SHIFT_0, 30, 200);
    bool found_tap = false;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_PRESS &&
            mock_event_log[i].value == 0x20) {
            found_tap = true;
            break;
        }
    }
    CHECK(found_tap, "thumb tap binding should fire on lone release");
    TEST_END();
}

/* Hold config with quick_tap_ms = 150 — used for Slice F repeat protection. */
static const struct chordis_hold_config hold_lshft_qt150 = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms = 200,
    .quick_tap_ms    = 150,
};

/*
 * 28. Slice F: quick_tap_ms repeat protection. After a tap on an HT key,
 *     a re-press of the same position within quick_tap_ms must be forced
 *     to tap (no hold), even if held past tapping_term_ms.
 */
static void test_holdtap_quick_tap_repeat(void) {
    TEST_BEGIN("F: quick_tap_ms forces tap on rapid re-press");
    /* First press: normal tap */
    press_char_ht(KANA_HI, 10, 0,  &hold_lshft_qt150);
    release_char(10, 20);
    expect_romaji("hi");

    /* Second press 60ms after release (< quick_tap_ms=150).
     * Quick-tap protection should suppress hold for this tracker. */
    press_char_ht(KANA_HI, 10, 80, &hold_lshft_qt150);

    /* Drain any pending timers — char_timeout, etc. The tracker should
     * never enter TRK_HOLD because quick_tap suppression dropped has_hold. */
    for (int i = 0; i < 4 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active()) break;
    }
    CHECK(!chordis_is_hold_active(), "hold must NOT activate within quick_tap_ms");

    release_char(10, 350);
    int hi_count = 0;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_KEYCODE_PRESS &&
            mock_event_log[i].value == ascii_to_encoded('h')) {
            hi_count++;
        }
    }
    CHECK(hi_count == 2, "expected 2 'h' presses (two taps), got %d", hi_count);
    CHECK(!chordis_is_hold_active(), "still no hold");
    TEST_END();
}

/*
 * 29. Slice F: outside the quick_tap window, hold still works normally.
 */
static void test_holdtap_quick_tap_window_expired(void) {
    TEST_BEGIN("F: re-press after quick_tap window → hold still works");
    press_char_ht(KANA_HI, 10, 0,  &hold_lshft_qt150);
    release_char(10, 20);
    expect_romaji("hi");

    /* Re-press 200ms after release (> quick_tap_ms=150) — protection
     * window has expired, so hold should activate normally. */
    press_char_ht(KANA_HI, 10, 220, &hold_lshft_qt150);
    for (int i = 0; i < 3 && !chordis_is_hold_active(); i++) {
        CHECK(mock_fire_pending_timer(), "timer should fire before HOLD");
    }
    CHECK(chordis_is_hold_active(), "hold active after tapping_term");
    release_char(10, 500);
    CHECK(!chordis_is_hold_active(), "hold cleared on release");
    TEST_END();
}

/*
 * 29b. Prior plain overlap: a later HT key must not lone-promote to HOLD
 *      on tapping_term alone. This is the core rolling fix.
 */
static void test_holdtap_prior_plain_blocks_lone_hold(void) {
    TEST_BEGIN("prior plain overlap blocks lone HOLD promotion");
    int off = 0;
    press_char(KANA_TO, 11, 0);                 /* prior plain */
    press_char_ht(KANA_KA, 10, 20, &hold_lshft_200);

    /* Prior plain is flushed immediately when the HT arrives. */
    off = expect_romaji_at(off, "to");

    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    CHECK(mock_fire_pending_timer(), "tapping_term fires but stays undecided");
    CHECK(!chordis_is_hold_active(), "hold must remain inactive");

    /* HT release should tap, not hold. */
    release_char(10, 260);
    off = expect_romaji_at(off, "ka");
    CHECK(!chordis_is_hold_active(), "still no hold after HT release");
    CHECK(off == mock_event_count, "no unexpected trailing events");
    TEST_END();
}

/*
 * 29b. Prior plain overlap must not hang forever once the older plain is no
 *      longer active by the time tapping_term fires. The blocking snapshot is
 *      taken at HT press, but lone HOLD promotion should resume after the
 *      older plain has been emitted/freed.
 */
static void test_holdtap_prior_plain_clears_before_tapping_term(void) {
    TEST_BEGIN("prior plain overlap clears before tapping_term → HOLD");
    int off = 0;
    press_char(KANA_TO, 11, 0);                 /* older plain */
    press_char_ht(KANA_KA, 10, 20, &hold_lshft_200);

    /* The older plain is emitted and freed immediately when the HT arrives. */
    off = expect_romaji_at(off, "to");

    /* Physical release arrives later, but the tracker is already gone. */
    release_char(11, 40);
    CHECK(off == mock_event_count, "prior plain release should not add output");

    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    CHECK(mock_fire_pending_timer(), "tapping_term fires and should promote");
    CHECK(chordis_is_hold_active(), "hold should activate once prior plain is gone");

    release_char(10, 260);
    CHECK(!chordis_is_hold_active(), "hold cleared on HT release");

    bool saw_press = false;
    bool saw_release = false;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_PRESS &&
            mock_event_log[i].value == HOLD_BINDING_PARAM) {
            saw_press = true;
        }
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_RELEASE &&
            mock_event_log[i].value == HOLD_BINDING_PARAM) {
            saw_release = true;
        }
    }
    CHECK(saw_press, "hold binding press expected");
    CHECK(saw_release, "hold binding release expected");
    TEST_END();
}

/*
 * A prior plain may remain physically down until after the HT tapping term.
 * Releasing that blocker must re-run the overdue hold decision instead of
 * leaving the HT undecided until it is released as a tap.
 */
static void test_holdtap_prior_plain_clears_after_tapping_term(void) {
    TEST_BEGIN("prior plain release after tapping_term → HOLD");
    int off = 0;
    press_char(KANA_TO, 11, 0);
    press_char_ht(KANA_KA, 10, 20, &hold_lshft_200);
    off = expect_romaji_at(off, "to");

    mock_advance_time(250);
    CHECK(!chordis_is_hold_active(),
          "prior plain should still block when tapping term first expires");

    release_char(11, 260);
    mock_advance_time(261);
    CHECK(chordis_is_hold_active(),
          "overdue hold should activate when the prior plain releases");

    release_char(10, 300);
    CHECK(!chordis_is_hold_active(), "hold cleared after HT release");
    CHECK(off + 2 == mock_event_count,
          "expected one hold press/release after prior kana");
    TEST_END();
}

/*
 * 29d. Prior plain overlap must not break combos that use a later partner.
 */
static void test_holdtap_prior_plain_does_not_break_combo(void) {
    TEST_BEGIN("prior plain overlap preserves later combo resolution");
    int off = 0;
    press_char(KANA_TO,    12, 0);               /* prior plain snapshot source */
    press_char_ht(KANA_HI, 10, 20, &hold_lshft_200);
    off = expect_romaji_at(off, "to");
    press_char(KANA_YU,    11, 40);              /* later combo partner */

    release_char(11, 60);
    release_char(10, 80);
    off = expect_romaji_at(off, "hyu");
    CHECK(!chordis_is_hold_active(), "combo path should not activate hold");
    CHECK(off == mock_event_count, "no unexpected trailing events");
    TEST_END();
}

/*
 * 29e. Prior HT-undecided is not a "prior plain" blocker. The later HT may
 *      still lone-promote normally, preserving multi-mod semantics.
 */
static void test_holdtap_prior_ht_does_not_block_lone_hold(void) {
    TEST_BEGIN("prior HT-undecided does not block later lone HOLD");
    press_char_ht(KANA_HI, 10, 0,  &hold_lctl_200);   /* prior HT */
    press_char_ht(KANA_KA, 11, 20, &hold_lshft_200);  /* later HT */

    /* Drain timers until both holds have activated. */
    bool saw_second = false;
    for (int i = 0; i < 6 && mock_fire_pending_timer(); i++) {
        if (chordis_is_hold_active() && mock_event_count >= 2) {
            saw_second = true;
            break;
        }
    }
    CHECK(saw_second, "later HT should still lone-promote with prior HT only");

    release_char(11, 300);
    release_char(10, 320);
    CHECK(!chordis_is_hold_active(), "holds cleared after release");
    TEST_END();
}

/*
 * 29f. A prior HOLD-resolved tracker is modifier context, not a prior plain
 *      blocker for a newly pressed HT.
 */
static void test_holdtap_prior_hold_does_not_block_new_hold(void) {
    TEST_BEGIN("prior HOLD-resolved does not block later lone HOLD");
    press_char_ht(KANA_HI, 10, 0, &hold_lctl_200);
    for (int i = 0; i < 3 && !chordis_is_hold_active(); i++) {
        CHECK(mock_fire_pending_timer(), "first timer should fire");
    }
    CHECK(chordis_is_hold_active(), "first hold active");

    press_char_ht(KANA_KA, 11, 250, &hold_lshft_200);
    for (int i = 0; i < 3 && mock_event_count < 2; i++) {
        CHECK(mock_fire_pending_timer(), "second timer should fire");
    }

    int hold_presses = 0;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_PRESS) {
            hold_presses++;
        }
    }
    CHECK(hold_presses == 2, "second HT should still promote with prior HOLD");

    release_char(11, 500);
    release_char(10, 520);
    CHECK(!chordis_is_hold_active(), "holds cleared after release");
    TEST_END();
}

/*
 * 29g. Real Naginata-shaped reproducer: the "na" key is not an HT key, but
 *      it carries a KANA_HANDAKUTEN face and therefore participates in combo
 *      lookups. Once that older plain key is physically released, the later
 *      HT must be free to lone-promote on tapping_term; the prior key must
 *      not drive hold-commit or leave the HT permanently blocked.
 */
static void test_holdtap_prior_combo_marker_key_release_unblocks_hold(void) {
    TEST_BEGIN("prior combo-marker key release unblocks later HT hold");
    int off = 0;
    uint32_t na_key[CHORDIS_KANA_SLOTS] = {
        KANA_NA, KANA_KUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN
    };
    uint32_t ru_key[CHORDIS_KANA_SLOTS] = {
        KANA_RU, KANA_YO, KANA_NONE, KANA_NONE, KANA_NONE
    };
    struct zmk_behavior_binding_event ev_na_press = { .position = 12, .timestamp = 0 };
    struct zmk_behavior_binding_event ev_na_rel   = { .position = 12, .timestamp = 60 };
    struct zmk_behavior_binding_event ev_ru_press = { .position = 10, .timestamp = 20 };

    press_kana(na_key, 12, 0);
    chordis_on_char_pressed(ru_key, ev_ru_press, &hold_lshft_200);
    release_char(12, 60);                    /* prior key released first */
    off = expect_romaji_at(off, "na");
    CHECK(!chordis_is_hold_active(), "hold should still be inactive before tapping_term");

    for (int i = 0; i < 5 && !chordis_is_hold_active(); i++) {
        CHECK(mock_fire_pending_timer(), "timer should fire before HOLD");
    }
    CHECK(chordis_is_hold_active(), "hold should activate after prior combo key release");

    release_char(10, 260);
    CHECK(!chordis_is_hold_active(), "hold cleared after HT release");
    CHECK(off + 2 == mock_event_count,
          "expected hold press+release after prior combo key release, got %d events",
          mock_event_count);
    (void)ev_na_press;
    (void)ev_na_rel;
    TEST_END();
}

/* ── Positional hold-tap lone hold (full positional E2E in test_adapters.c) */

static const int32_t trigger_positions_g[] = { 20 };
static const struct chordis_hold_config hold_lshft_positional = {
    .binding = { .behavior_dev = "hold_dummy",
                 .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
    .tapping_term_ms = 200,
    .quick_tap_ms    = 0,
    .hold_trigger_positions       = trigger_positions_g,
    .hold_trigger_positions_count = 1,
};

/*
 * 30. Positional hold-tap — HT held alone (no partner ever) still resolves to
 *     HOLD on tapping_term (spec §5.9.5).
 */
static void test_holdtap_positional_lone_hold(void) {
    TEST_BEGIN("positional: lone hold → HOLD on tapping_term");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_positional);
    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    CHECK(mock_fire_pending_timer(), "tapping_term fires");
    CHECK(chordis_is_hold_active(), "hold should be active (no partner)");
    release_char(10, 500);
    CHECK(!chordis_is_hold_active(), "hold cleared");
    TEST_END();
}

/*
 * 35. Regression: flush while TRK_HOLD is active must release the hold
 *     binding. Without this, auto-off (triggered by e.g. Ctrl+X while a
 *     home-row-mod is held) would leave the HID modifier stuck down until
 *     a keyboard reset.
 */
static void test_holdtap_flush_releases_hold(void) {
    TEST_BEGIN("regression: flush releases active hold binding");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    /* Drive the tracker into TRK_HOLD */
    CHECK(mock_fire_pending_timer(), "char_timeout fires");
    CHECK(mock_fire_pending_timer(), "tapping_term fires");
    CHECK(chordis_is_hold_active(), "hold should be active");
    CHECK(mock_event_count == 1, "hold BIND_PRESS expected, got %d", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS, "[0] BIND_PRESS");

    /* Simulate auto-off: flush without the physical key having been released */
    chordis_engine_flush(300);

    /* Flush must emit BIND_RELEASE for the held hold-binding */
    CHECK(mock_event_count == 2, "BIND_RELEASE expected after flush, got %d",
          mock_event_count);
    CHECK(mock_event_log[1].kind  == MOCK_EVT_BINDING_RELEASE, "[1] BIND_RELEASE");
    CHECK(mock_event_log[1].value == HOLD_BINDING_PARAM,       "[1] hold binding");
    CHECK(!chordis_is_hold_active(), "hold cleared after flush");

    /* Late physical release (layer is off in reality; here we just verify
     * the engine is in a clean state and no crash / spurious output). */
    release_char(10, 400);
    CHECK(mock_event_count == 2, "no extra events on late release, got %d",
          mock_event_count);
    TEST_END();
}

static void test_flush_cancels_reused_tracker_timer(void) {
    TEST_BEGIN("regression: flush cancels timers before tracker reuse");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE
    };

    chordis_on_char_pressed(kana,
        (struct zmk_behavior_binding_event){ .position = 10, .timestamp = 0 },
        &hold_lshft_200);
    mock_advance_time(50);
    chordis_engine_flush(50);
    mock_reset();

    chordis_on_char_pressed(kana,
        (struct zmk_behavior_binding_event){ .position = 10, .timestamp = 60 },
        &hold_lshft_200);
    mock_advance_time(259);
    CHECK(!chordis_is_hold_active(), "reused tracker must not inherit the old deadline");
    mock_advance_time(260);
    CHECK(chordis_is_hold_active(), "new tracker resolves only at its own deadline");
    release_char(10, 270);
    TEST_END();
}

static void test_stale_timeout_does_not_resolve_new_interaction(void) {
    TEST_BEGIN("stale timeout cannot resolve a new interaction");
    press_char(KEY_1, 10, 0);
    struct k_work_delayable *stale = find_active_timer_due_at(100);
    CHECK(stale != NULL, "first char timeout should be scheduled");

    chordis_engine_flush(10);
    int off = expect_raw_keycode_at(0, ENC(0x1e), "KEY_1");
    press_char(KEY_2, 11, 20);

    /* Model the old callback completing after timeout_work was canceled and
     * reused for the second character. */
    mock_set_time(30);
    stale->handler((struct k_work *)stale);
    CHECK(off == mock_event_count,
          "stale callback must not emit the second character early");

    mock_advance_time(120);
    off = expect_raw_keycode_at(off, ENC(0x1f), "KEY_2");
    CHECK(off == mock_event_count, "second character should emit at its deadline");
    TEST_END();
}

static void test_combo_deadline_is_per_tracker(void) {
    TEST_BEGIN("combo timeout is anchored to each tracker press");
    press_char_ht(KANA_HI, 40, 0, &hold_lshft_1000_quick_5000);
    press_char_ht(KANA_HI, 41, 200, &hold_lshft_1000_quick_5000);

    CHECK(mock_fire_pending_timer(), "first combo deadline should fire");
    CHECK(mock_event_count == 0,
          "first deadline must not expire the later tracker");

    press_char(KANA_YU, 42, 350);
    release_char(42, 360);
    release_char(41, 370);
    int off = expect_romaji_at(0, "hyu");
    release_char(40, 380);
    off = expect_romaji_at(off, "hi");
    CHECK(off == mock_event_count, "later tracker alone should form the combo");
    TEST_END();
}

static void test_late_event_cannot_extend_combo_deadline(void) {
    TEST_BEGIN("late event cannot beat an undispatched combo timeout");
    press_char(KANA_HI, 10, 0);

    /* Advance the clock without dispatching work, then deliver a key which
     * would have formed a combo inside the acceptance window. */
    mock_set_time(350);
    press_char(KANA_YU, 11, 350);
    release_char(11, 360);
    expect_romaji("hiyu");
    TEST_END();
}

static void test_equal_timestamp_tracker_order_uses_position(void) {
    TEST_BEGIN("equal timestamp trackers use position order");
    press_char_ht(KANA_TO, 20, 0, &hold_lshft_1000_quick_5000);
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_1000_quick_5000);
    CHECK(chordis_engine_flush(10) == 0, "flush should succeed");
    expect_romaji("kato");
    TEST_END();
}

static void test_quick_tap_last_tapped_requires_same_position(void) {
    TEST_BEGIN("quick-tap: only consecutive same-position tap triggers quick-tap (ZMK std)");
    /* Tap pos 30, then tap pos 31 in between -> pos 30 must NOT quick-tap. */
    press_char_ht(KANA_HI, 30, 0, &hold_lshft_1000_quick_5000);
    release_char(30, 10);
    press_char(KANA_KA, 31, 20);
    release_char(31, 30);
    mock_advance_time(125);

    press_char_ht(KANA_HI, 30, 130, &hold_lshft_1000_quick_5000);
    mock_advance_time(1130);
    CHECK(chordis_is_hold_active(),
          "intervening different key must clear quick-tap for pos 30");
    release_char(30, 1140);

    /* Confirmed HOLD does NOT update last_tapped: immediate re-press of pos 30
     * still allows HOLD (e.g. Cmd+C -> Cmd+V). */
    mock_reset();
    press_char_ht(KANA_HI, 30, 2000, &hold_lshft_qt150);
    mock_advance_time(2200);
    CHECK(chordis_is_hold_active(), "first hold active");
    release_char(30, 2250);
    CHECK(!chordis_is_hold_active(), "first hold released");

    press_char_ht(KANA_HI, 30, 2280, &hold_lshft_qt150);
    mock_advance_time(2480);
    CHECK(chordis_is_hold_active(),
          "confirmed HOLD must not trigger quick-tap on rapid re-press");
    release_char(30, 2500);
    TEST_END();
}

static void test_flush_failure_does_not_emit_under_stuck_hold(void) {
    TEST_BEGIN("flush failure defers kana until hold release succeeds");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    CHECK(mock_fire_pending_timer(), "char timeout should fire");
    CHECK(mock_fire_pending_timer(), "tapping term should activate hold");
    press_char(KANA_TO, 11, 210);
    CHECK(mock_event_count == 1, "only hold press should be visible");

    mock_binding_release_error = -5;
    CHECK(chordis_engine_flush(220) == -5,
          "flush must report the failed hold release");
    CHECK(mock_event_count == 1,
          "kana must remain buffered while the modifier may be stuck");

    mock_binding_release_error = 0;
    CHECK(mock_fire_pending_timer(), "hold release retry should fire");
    CHECK(chordis_engine_flush(240) == 0,
          "flush should succeed after release retry");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "hold release must precede buffered kana");
    int off = expect_romaji_at(2, "to");
    CHECK(off == mock_event_count, "buffered kana should emit after release");
    TEST_END();
}

/*
 * 36. Regression: an active TRK_HOLD tracker must NOT be visible to the
 *     combo / partition iterators. Before the fix, tracker_first()/_second()
 *     iterated all in_use trackers including TRK_HOLD ones, so the modifier
 *     tracker would be picked up as t1 in CHAR_WAIT combo logic. The
 *     subsequent tracker_free() then dropped the HOLD slot WITHOUT invoking
 *     the hold binding's release — the host modifier got stuck and the
 *     modifier's kana mapping leaked into combo lookups (manifesting as
 *     mysterious sequences like "C-h C-i" when X (ひ) was pressed).
 *
 *     This test pins down the contract: with a HOLD active, a normal kana
 *     press must allocate its own tracker without disturbing the HOLD, and
 *     a subsequent release of the HOLD via the normal release path must
 *     emit BIND_RELEASE.
 */
static void test_holdtap_hold_invisible_to_combo_iter(void) {
    TEST_BEGIN("regression: TRK_HOLD invisible to combo iterators");
    /* Press an HT char and drive it into TRK_HOLD. */
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    CHECK(mock_fire_pending_timer(), "char_timeout fires (extends due to HT)");
    CHECK(mock_fire_pending_timer(), "tapping_term fires → TRK_HOLD");
    CHECK(chordis_is_hold_active(), "hold active");
    CHECK(mock_event_count == 1, "BIND_PRESS expected, got %d", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS, "[0] BIND_PRESS");

    /* Press a normal kana key (KANA_HI). The combo iterator must not pick
     * up the HOLD tracker — t1 should be NULL on the first iteration so the
     * normal CHAR_WAIT entry path runs. The HOLD tracker stays active. */
    press_char(KANA_HI, 11, 300);
    CHECK(chordis_is_hold_active(), "hold still active after kana press");
    CHECK(mock_event_count == 1, "no extra events (kana buffered), got %d",
          mock_event_count);

    /* Release the HOLD via the normal hold-tap release path — must emit
     * BIND_RELEASE. */
    release_char(11, 350);
    release_char(10, 360);
    CHECK(!chordis_is_hold_active(), "hold cleared after release");
    /* Search for BIND_RELEASE matching HOLD_BINDING_PARAM in the log. */
    bool saw_release = false;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind  == MOCK_EVT_BINDING_RELEASE &&
            mock_event_log[i].value == HOLD_BINDING_PARAM) {
            saw_release = true;
            break;
        }
    }
    CHECK(saw_release, "hold binding BIND_RELEASE expected in log");
    TEST_END();
}

/* The newest matching tracker wins even when an older unrelated HT sidecar
 * remains undecided. */
static void test_combo_uses_newest_matching_tracker(void) {
    TEST_BEGIN("combo selection: newest matching tracker wins");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    press_char_ht(KANA_HI, 11, 5, &hold_lshft_200);
    press_char(KANA_YU, 12, 10);
    release_char(12, 20);
    release_char(11, 25);
    release_char(10, 30);
    mock_advance_time(110);
    expect_romaji("hyuka");
    TEST_END();
}

/* Earlier plain + later HT: under balanced, releasing HT within grace forms
 * combo; holding past grace commits prior plain as kana then activates HOLD
 * (without clamping up to tapping-term-ms, spec §5.9.4). */
static void test_prior_plain_later_ht_tap_forms_combo(void) {
    TEST_BEGIN("rolling: prior plain + later HT tap → combo (within balanced grace)");
    press_char(KANA_HI, 10, 0);
    press_char_ht(KANA_YU, 11, 20, &hold_lshft_200);
    release_char(10, 80);
    CHECK(mock_event_count == 0, "prior plain must remain pending during 30ms grace");
    release_char(11, 100);
    expect_romaji("hyu");
    TEST_END();
}

/* Earlier plain + later HT: once hold wins, the earlier kana must be emitted
 * before the modifier binding is pressed. */
static void test_prior_plain_later_ht_hold_commits_prior_first(void) {
    TEST_BEGIN("rolling: prior plain + later HT hold → prior kana then hold");
    press_char(KANA_HI, 10, 0);
    press_char_ht(KANA_YU, 11, 20, &hold_lshft_200);
    release_char(10, 80);
    mock_advance_time(250);

    int next = expect_romaji_at(0, "hi");
    CHECK(next < mock_event_count, "hold press must follow prior kana");
    CHECK(mock_event_log[next].kind == MOCK_EVT_BINDING_PRESS,
          "expected hold press after prior kana");
    CHECK(mock_event_log[next].value == HOLD_BINDING_PARAM,
          "expected configured hold binding");
    CHECK(chordis_is_hold_active(), "later HT should be held");

    release_char(11, 300);
    CHECK(!chordis_is_hold_active(), "hold should release");
    TEST_END();
}

/* A thumb interaction claims the character's tap role even when the
 * per-key tapping term is shorter than the global thumb timeout. */
static void test_thumb_claim_cancels_short_hold_timer(void) {
    static const struct chordis_hold_config hold_lshft_50 = {
        .binding = { .behavior_dev = "hold_dummy",
                     .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
        .tapping_term_ms = 50,
    };
    TEST_BEGIN("timing: thumb claim beats short tapping-term");
    press_char_ht_shift(KANA_HI, KANA_KA, 10, 0, &hold_lshft_50);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    mock_advance_time(60);
    release_char(10, 70);
    mock_advance_time(130);
    expect_romaji("ka");
    CHECK(!chordis_is_hold_active(), "thumb-claimed tracker must not become hold");
    release_thumb(CHORDIS_SHIFT_0, 30, 80);
    TEST_END();
}

/* A pending combo may coexist with another HT tracker. Explicit flush must
 * preserve both the combo and the sidecar. */
static void test_flush_pending_combo_preserves_sidecar(void) {
    TEST_BEGIN("flush: pending combo preserves unrelated HT sidecar");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    press_char_ht(KANA_KA, 11, 5, &hold_lshft_200);
    press_char(KANA_YU, 12, 10);
    chordis_engine_flush(20);
    expect_romaji("hyuka");
    TEST_END();
}

/* Releasing an unrelated HT sidecar after combo+thumb resolution must consume
 * it as a tap and cancel its hold timer. */
static void test_combo_thumb_does_not_strand_ht_sidecar(void) {
    TEST_BEGIN("thumb: combo resolution does not strand HT sidecar");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    press_char_ht(KANA_KA, 11, 5, &hold_lshft_200);
    press_char(KANA_YU, 12, 10);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    release_char(11, 30);
    mock_advance_time(250);
    expect_romaji("hyuka");
    CHECK(!chordis_is_hold_active(), "released sidecar must not activate hold");
    release_thumb(CHORDIS_SHIFT_0, 30, 260);
    TEST_END();
}

static void test_external_binding_boundary_commits_pending_kana(void) {
    TEST_BEGIN("external binding boundary commits earlier kana first");
    press_char(KANA_HI, 10, 0);
    chordis_engine_commit_before_external_binding(20);
    struct zmk_behavior_binding modifier = {
        .behavior_dev = "kp_dummy", .param1 = HOLD_BINDING_PARAM,
    };
    struct zmk_behavior_binding_event event = {
        .position = 20, .timestamp = 20,
    };
    zmk_behavior_invoke_binding(&modifier, event, true);

    int next = expect_romaji_at(0, "hi");
    CHECK(next < mock_event_count, "modifier press should follow prior kana");
    CHECK(mock_event_log[next].kind == MOCK_EVT_BINDING_PRESS,
          "expected external binding press after prior kana");
    TEST_END();
}

static void test_hold_release_failure_retries_without_losing_state(void) {
    TEST_BEGIN("release failure keeps hold state until retry succeeds");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    mock_advance_time(250);
    CHECK(chordis_is_hold_active(), "hold should be active");

    mock_binding_release_error = -5;
    release_char(10, 260);
    CHECK(chordis_is_hold_active(), "failed release must retain hold state");

    mock_binding_release_error = 0;
    mock_advance_time(280);
    CHECK(!chordis_is_hold_active(), "scheduled retry should clear hold");
    CHECK(mock_event_log[mock_event_count - 1].kind == MOCK_EVT_BINDING_RELEASE,
          "successful retry should invoke release");
    TEST_END();
}

static void test_holdtap_shorter_later_term_preserves_prior_ht(void) {
    TEST_BEGIN("later shorter tapping-term preserves earlier undecided HT");
    static const struct chordis_hold_config hold_300 = {
        .binding = {
            .behavior_dev = "hold_dummy",
            .param1 = 0xCAFE0300,
        },
        .tapping_term_ms = 300,
    };
    static const struct chordis_hold_config hold_100 = {
        .binding = {
            .behavior_dev = "hold_dummy",
            .param1 = 0xCAFE0100,
        },
        .tapping_term_ms = 100,
    };

    press_char_ht(KANA_KA, 10, 0, &hold_300);
    press_char_ht(KANA_TO, 11, 20, &hold_100);

    mock_advance_time(119);
    CHECK(mock_event_count == 0, "neither hold may activate before its deadline");
    mock_advance_time(120);
    CHECK(mock_event_count == 1, "shorter later HT should activate first");
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[0].value == 0xCAFE0100,
          "later HT binding should activate without flushing the earlier HT");

    mock_advance_time(300);
    CHECK(mock_event_count == 2, "earlier HT should retain its own deadline");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[1].value == 0xCAFE0300,
          "earlier HT binding should activate independently");

    release_char(11, 310);
    release_char(10, 320);
    CHECK(mock_event_count == 4, "both hold bindings should release");
    TEST_END();
}

static void test_queued_hold_uses_absolute_deadline(void) {
    TEST_BEGIN("queued hold uses event timestamp as absolute deadline");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE
    };

    /* Model a position event timestamped at 0 that reaches the behavior at
     * uptime 100. The remaining tapping term is 100ms, not a fresh 200ms. */
    mock_set_time(100);
    chordis_on_char_pressed(
        kana,
        (struct zmk_behavior_binding_event){ .position = 10, .timestamp = 0 },
        &hold_lshft_200);

    mock_advance_time(199);
    CHECK(!chordis_is_hold_active(), "hold must not activate before t=200");
    mock_advance_time(200);
    CHECK(chordis_is_hold_active(), "hold must activate at timestamp+term");
    CHECK(mock_event_count == 1 &&
              mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS,
          "exactly one hold press expected at the absolute deadline");
    release_char(10, 210);
    TEST_END();
}

static void test_late_release_cannot_beat_undispatched_tapping_term(void) {
    TEST_BEGIN("late release cannot beat an undispatched tapping-term");

    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);

    /* Model a busy workqueue: uptime has passed the term, but its callback
     * has not run before the physical OFF reaches the behavior. */
    mock_set_time(250);
    chordis_on_char_released(
        (struct zmk_behavior_binding_event){ .position = 10,
                                             .timestamp = 250 });

    CHECK(mock_event_count == 2,
          "deadline must produce matched hold press/release, got %d",
          mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[0].value == HOLD_BINDING_PARAM,
          "hold press must precede the late release");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[1].value == HOLD_BINDING_PARAM,
          "late physical OFF must release the established hold");
    CHECK(!chordis_is_hold_active(), "hold must be released");
    TEST_END();
}

static void test_pending_binding_release_defers_physical_off_output(void) {
    TEST_BEGIN("pending binding release defers physical OFF output");
    static const struct chordis_hold_config hold_1000 = {
        .binding = {
            .behavior_dev = "hold_b",
            .param1 = 0xB001,
        },
        .tapping_term_ms = 1000,
    };

    /* Trigger a deferred binding release via chordis_binding_release_or_defer
     * while an HT tracker is undecided. */
    press_char_ht(KANA_TO, 11, 10, &hold_1000);
    struct zmk_behavior_binding stuck_b = {
        .behavior_dev = "base_dummy",
        .param1 = 0xC001,
    };
    struct zmk_behavior_binding_event stuck_ev = {
        .position = 12,
        .timestamp = 100,
    };
    mock_set_time(100);
    mock_binding_release_error = -5;
    CHECK(chordis_binding_release_or_defer(&stuck_b, stuck_ev) == -5,
          "failed release must be deferred");
    CHECK(chordis_binding_release_pending(),
          "failed binding release must remain pending");

    mock_set_time(105);
    chordis_on_char_released(
        (struct zmk_behavior_binding_event){ .position = 11,
                                             .timestamp = 105 });
    CHECK(mock_event_count == 0,
          "deferred physical OFF must not emit kana under the stuck binding");

    /* Let B's tapping-term become overdue while release retries continue.
     * Its timer may wake, but must not emit under the unresolved binding. */
    mock_advance_time(1010);
    CHECK(mock_event_count == 0,
          "due timers must remain output-silent while release is pending");

    mock_binding_release_error = 0;
    mock_advance_time(1020);
    CHECK(!chordis_binding_release_pending(),
          "successful retry must clear pending state");
    CHECK(mock_event_count == 5,
          "retry release plus deferred 'to' expected, got %d",
          mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[0].value == 0xC001,
          "stuck binding must release before deferred kana");
    CHECK(expect_romaji_at(1, "to") == 5,
          "deferred HT tap must emit after the binding release");
    TEST_END();
}

static void test_queued_hold_commit_uses_absolute_deadline(void) {
    TEST_BEGIN("queued hold-commit uses release timestamp as absolute deadline");
    static const struct chordis_hold_config hold_hapr_230 = {
        .binding = {
            .behavior_dev = "hold_dummy",
            .param1 = HOLD_BINDING_PARAM,
        },
        .tapping_term_ms = 200,
        .hold_after_partner_release_ms = 230,
    };
    press_char(KANA_HI, 10, 0);
    press_char_ht(KANA_YU, 11, 20, &hold_hapr_230);

    /* The release occurred at t=50 but was queued until uptime 200. Its
     * partner grace still ends at 280, not 230ms after delivery. */
    mock_set_time(200);
    chordis_on_char_released(
        (struct zmk_behavior_binding_event){ .position = 10, .timestamp = 50 });

    mock_advance_time(279);
    CHECK(!chordis_is_hold_active(), "hold-commit must wait through t=279");
    mock_advance_time(280);
    CHECK(chordis_is_hold_active(),
          "hold-commit must fire at release timestamp plus grace");
    CHECK(mock_event_count >= 5 &&
              mock_event_log[4].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[4].value == HOLD_BINDING_PARAM,
          "hold binding should activate at the absolute commit deadline");
    release_char(11, 290);
    TEST_END();
}

static void test_thumb_tap_release_failure_is_retried(void) {
    TEST_BEGIN("thumb tap release failure is retried and blocks new input");

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    mock_binding_release_error = -5;
    release_thumb(CHORDIS_SHIFT_0, 30, 50);
    CHECK(mock_event_count == 1 &&
              mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS,
          "failed thumb tap release must leave only its press visible");
    CHECK(chordis_binding_release_pending(),
          "failed release must be retained for retry");

    press_char(KANA_KA, 10, 55);
    release_char(10, 56);
    CHECK(mock_event_count == 1,
          "new Chordis input must be suppressed while release is pending");
    CHECK(chordis_engine_flush(56) < 0,
          "flush must defer while binding state is uncertain");

    mock_binding_release_error = 0;
    mock_advance_time(60);
    CHECK(!chordis_binding_release_pending(),
          "successful retry must clear pending state");
    CHECK(mock_event_count == 2 &&
              mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "retry must deliver the matching binding release");
    TEST_END();
}

/* ── Main ─────────────────────────────────────────────────── */

/* ── Kogaki (小書き) combo tests ──────────────────────────── */

/*
 * Kogaki + よ → ょ (basic combo).
 * Q (KANA_KOGAKI) + よ key simultaneously → KANA_SMALL_YO.
 */
static void test_kogaki_combo_basic(void) {
    TEST_BEGIN("kogaki: Q+よ → ょ");
    press_char(KANA_KOGAKI, 0, 0);
    press_char(KANA_YO, 11, 30);
    release_char(11, 60);
    expect_romaji("xyo");
    release_char(0, 80);
    TEST_END();
}

/*
 * Kogaki + あ → ぁ (vowel variant).
 */
static void test_kogaki_combo_vowel(void) {
    TEST_BEGIN("kogaki: Q+あ → ぁ");
    press_char(KANA_KOGAKI, 0, 0);
    press_char(KANA_A, 11, 30);
    release_char(11, 60);
    expect_romaji("xa");
    release_char(0, 80);
    TEST_END();
}

/*
 * Kogaki + つ → っ.
 */
static void test_kogaki_combo_tu(void) {
    TEST_BEGIN("kogaki: Q+つ → っ");
    press_char(KANA_KOGAKI, 0, 0);
    press_char(KANA_TU, 11, 30);
    release_char(11, 60);
    expect_romaji("xtu");
    release_char(0, 80);
    TEST_END();
}

/*
 * Kogaki alone → no output (marker only, no romaji).
 */
static void test_kogaki_alone_silent(void) {
    TEST_BEGIN("kogaki: Q alone → no output");
    press_char(KANA_KOGAKI, 0, 0);
    release_char(0, 50);
    /* KANA_KOGAKI has no romaji entry — output_kana skips it */
    CHECK(mock_event_count == 0, "kogaki alone should produce no output");
    TEST_END();
}

/*
 * Kogaki + non-matching key (e.g. か) → separate output (no combo).
 * Kogaki produces nothing, か outputs normally.
 */
static void test_kogaki_no_match(void) {
    TEST_BEGIN("kogaki: Q+か → no combo, か only");
    press_char(KANA_KOGAKI, 0, 0);
    press_char(KANA_KA, 11, 30);
    release_char(11, 60);
    CHECK(mock_fire_pending_timer(), "timer should fire for KA");
    /* KOGAKI has no romaji → silent. KA outputs "ka". */
    expect_romaji("ka");
    release_char(0, 80);
    TEST_END();
}

/*
 * Reverse order: よ first, then kogaki → still ょ (bidirectional lookup).
 */
static void test_kogaki_reverse_order(void) {
    TEST_BEGIN("kogaki: よ+Q (reverse) → ょ");
    press_char(KANA_YO, 11, 0);
    press_char(KANA_KOGAKI, 0, 30);
    release_char(0, 60);
    expect_romaji("xyo");
    release_char(11, 80);
    TEST_END();
}

/* ── CDIS_KEY (raw keycode in kana slot) tests ───────────── */

/*
 * CDIS_KEY: single char with CDIS_KEY(BSPC) on unshifted face → timeout → BSPC tap.
 */
static void test_cis_key_single_unshifted(void) {
    TEST_BEGIN("CDIS_KEY: single char unshifted → BSPC");
    press_char(CDIS_KEY(BSPC), 10, 0);
    CHECK(mock_event_count == 0, "no output before timeout");
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_raw_keycode(BSPC, "BSPC");
    TEST_END();
}

/*
 * CDIS_KEY: char has kana on unshifted, CDIS_KEY(BSPC) on center-shift face.
 * Thumb+char → shifted face → BSPC tap.
 */
static void test_cis_key_shifted_face(void) {
    TEST_BEGIN("CDIS_KEY: thumb+char → shifted CDIS_KEY(BSPC)");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_VU, CDIS_KEY(BSPC), KANA_NONE, KANA_NONE, KANA_NONE
    };
    press_kana(kana, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 20);
    CHECK(mock_event_count == 0, "no output yet");
    CHECK(mock_fire_pending_timer(), "timeout should fire");
    expect_raw_keycode(BSPC, "BSPC");
    TEST_END();
}

/*
 * CDIS_KEY: unshifted face is kana, no thumb → normal romaji output.
 * Ensures CDIS_KEY on a different face doesn't interfere.
 */
static void test_cis_key_kana_face_unaffected(void) {
    TEST_BEGIN("CDIS_KEY: kana face unaffected by CDIS_KEY on shift face");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_VU, CDIS_KEY(BSPC), KANA_NONE, KANA_NONE, KANA_NONE
    };
    press_kana(kana, 10, 0);
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_romaji("vu");  /* unshifted face = kana, not raw keycode */
    TEST_END();
}

/*
 * CDIS_KEY: CDIS_KEY(LEFT) — arrow key, not just BSPC.
 */
static void test_cis_key_left_arrow(void) {
    TEST_BEGIN("CDIS_KEY: LEFT arrow via CDIS_KEY");
    press_char(CDIS_KEY(LEFT), 10, 0);
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_raw_keycode(LEFT, "LEFT");
    TEST_END();
}

/*
 * CDIS_KEY: CDIS_KEY(LS(BSPC)) — modifier-wrapped keycode.
 * Verifies that modifier bits in the encoded keycode are preserved.
 */
static void test_cis_key_with_modifier(void) {
    TEST_BEGIN("CDIS_KEY: LS(BSPC) modifier-wrapped keycode");
    press_char(CDIS_KEY(LS(BSPC)), 10, 0);
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_raw_keycode(LS(BSPC), "LS(BSPC)");
    TEST_END();
}

/*
 * CDIS_KEY: KANA_NONE still produces no output (regression guard).
 */
static void test_cis_key_none_still_silent(void) {
    TEST_BEGIN("CDIS_KEY: KANA_NONE still silent");
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE
    };
    press_kana(kana, 10, 0);
    CHECK(mock_fire_pending_timer(), "timer should fire");
    CHECK(mock_event_count == 0, "no output for KANA_NONE");
    TEST_END();
}

/*
 * CDIS_KEY: char release before timeout (sequential path) with CDIS_KEY.
 */
static void test_cis_key_release_before_timeout(void) {
    TEST_BEGIN("CDIS_KEY: char released before timeout → still outputs on timer");
    press_char(CDIS_KEY(BSPC), 10, 0);
    release_char(10, 50);
    CHECK(mock_event_count == 0, "no output on release");
    CHECK(mock_fire_pending_timer(), "timer should fire");
    expect_raw_keycode(BSPC, "BSPC");
    TEST_END();
}

/* ── Host Input Source Sync (v2, S2 unidirectional) tests ── */

static void sync_init_default_sources(void) {
    const struct chordis_input_source defaults[] = {
        { .source_id = 0, .layer = 0, .keycode = LANG2 },
        { .source_id = 1, .layer = 1, .keycode = LANG1 },
    };
    chordis_sources_set(defaults, 2);
    chordis_host_sync_init();
}

static void sync_make_req(uint8_t out[CHORDIS_HOST_SYNC_REPORT_SIZE],
                          uint8_t cmd, uint8_t source_id) {
    memset(out, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    out[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    out[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    out[2] = CHORDIS_HOST_SYNC_VERSION;
    out[3] = cmd;
    out[4] = source_id;
}

static void sync_make_source_req(uint8_t out[CHORDIS_HOST_SYNC_REPORT_SIZE],
                                 uint8_t source_id, uint8_t flags) {
    memset(out, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    out[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    out[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    out[2] = CHORDIS_HOST_SYNC_VERSION;
    out[3] = CHORDIS_SYNC_CMD_SOURCE;
    out[4] = source_id;
    out[5] = flags;
}

static void test_host_sync_query_is_read_only(void) {
    TEST_BEGIN("host-sync: QUERY is read-only and does not set helper_known");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_QUERY, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);

    CHECK(rsp[0] == 'C' && rsp[1] == 'S' && rsp[2] == CHORDIS_HOST_SYNC_VERSION, "valid v2 header");
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "ACK expected");
    CHECK(rsp[4] == 0, "source_id initially 0");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_ME) != 0, "USB sender is active");
    CHECK(rsp[6] == CHORDIS_SYNC_SENDER_USB, "USB sender code");
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()),
          "QUERY must not mark helper_known");
    CHECK(mock_event_count == 0, "no keycodes emitted");
    TEST_END();
}

static void test_host_sync_rejects_bad_packets(void) {
    TEST_BEGIN("host-sync: bad header, v1 version, short len, and unknown cmd return ERR");
    sync_init_default_sources();

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0}, rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    /* Bad magic */
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "bad magic -> ERR_BAD_HEADER");

    /* Legacy v1 packet must be rejected explicitly */
    sync_make_req(req, CHORDIS_SYNC_CMD_QUERY, 0);
    req[2] = 0x01;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(rsp[2] == CHORDIS_HOST_SYNC_VERSION &&
              rsp[3] == CHORDIS_SYNC_RSP_ERR &&
              rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "v1 packet -> ERR_BAD_HEADER reporting fw v2");

    /* Short packet */
    sync_make_req(req, CHORDIS_SYNC_CMD_QUERY, 0);
    chordis_host_sync_handle_packet(req, 4, chordis_sync_ep_usb(), 0, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "short packet -> ERR_BAD_HEADER");

    /* Unknown command */
    sync_make_req(req, 0x99, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_CMD,
          "unknown cmd -> ERR_BAD_CMD");
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()),
          "invalid packet must not mark helper_known");

    /* Format busy error helper */
    chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BUSY, chordis_sync_ep_ble(2), rsp);
    CHECK(rsp[0] == 'C' && rsp[1] == 'S' && rsp[2] == CHORDIS_HOST_SYNC_VERSION, "err header");
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BUSY,
          "busy err code");
    CHECK(rsp[6] == (CHORDIS_SYNC_SENDER_BLE_BASE + 2), "ble profile 2 sender");
    TEST_END();
}

static void test_host_sync_ime_on_off_no_keycode(void) {
    TEST_BEGIN("host-sync: active SOURCE 1/0 switches layer without emitting IME keycodes");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);

    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[4] == 1, "ACK source_id=1");
    CHECK((mock_active_layers_mask & (1u << 1)) != 0, "layer 1 activated");
    CHECK(chordis_engine_get_active_layer() == 1, "engine active_layer=1");
    CHECK(chordis_host_sync_get_source_id() == 1, "public source_id=1");
    CHECK(chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "helper_known=true");
    CHECK(mock_event_count == 0, "no LANG1 emitted");

    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);

    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[4] == 0, "ACK source_id=0");
    CHECK((mock_active_layers_mask & (1u << 1)) == 0, "layer 1 deactivated");
    CHECK(chordis_engine_get_active_layer() == -1, "engine active_layer=-1");
    CHECK(chordis_host_sync_get_source_id() == 0, "public source_id=0");
    CHECK(mock_event_count == 0, "no LANG2 emitted");
    TEST_END();
}

static void test_host_sync_off_cancels_pending_kana_and_thumb(void) {
    TEST_BEGIN("host-sync: SOURCE 0 cancels pending kana and unused thumb without output");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    /* Pending character in CHAR_WAIT */
    press_char(KANA_KA, 10, 10);
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(rsp[4] == 0 && chordis_engine_get_active_layer() == -1, "layer OFF immediately");
    CHECK(mock_event_count == 0, "pending kana cancelled, not emitted as ASCII");
    CHECK(!mock_fire_pending_timer(), "char timeout timer cancelled");
    release_char(10, 30);
    CHECK(mock_event_count == 0, "late release ignored");

    /* Re-enable, hold unused thumb in THUMB_HELD, then host SOURCE 0 */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 40, rsp);
    press_thumb(CHORDIS_SHIFT_0, 30, 50);
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 60, rsp);
    CHECK(rsp[4] == 0 && chordis_engine_get_active_layer() == -1, "layer OFF immediately");
    CHECK(mock_event_count == 0, "unused thumb tap cancelled, not emitted");
    release_thumb(CHORDIS_SHIFT_0, 30, 70);
    CHECK(mock_event_count == 0, "late thumb release ignored");
    TEST_END();
}

static void test_host_sync_off_deferred_during_mod_and_cancelled_by_on(void) {
    TEST_BEGIN("host-sync: SOURCE 0 deferred during explicit mod, cancelled by SOURCE 1");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    mock_explicit_mods = MOD_LGUI;
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);

    CHECK(rsp[4] == 0, "ACK reports logical source_id=0");
    CHECK(chordis_engine_get_active_layer() == 1, "layer stays ON while mod held");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_PENDING_OFF) != 0, "PENDING_OFF flag set");
    CHECK(chordis_engine_is_pending_off(), "engine pending_off armed");

    /* Host switches back to SOURCE 1 before mod is released -> cancels HOST_SYNC pending_off */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_PENDING_OFF) == 0, "PENDING_OFF cleared by SOURCE 1");
    CHECK(!chordis_engine_is_pending_off(), "engine pending_off cleared");

    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(30) < 0, "no pending off to complete");
    CHECK(chordis_engine_get_active_layer() == 1, "layer remains ON");
    TEST_END();
}

static void test_host_sync_off_sync_complete_on_press_prevents_race(void) {
    TEST_BEGIN("host-sync: pending OFF completes synchronously on next press after mod release");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    mock_explicit_mods = MOD_LGUI;
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_engine_is_pending_off(), "pending_off armed");
    CHECK(chordis_engine_complete_pending_off_if_ready(15) < 0, "cannot complete while mod held");

    /* Mod released, next key arrives before workqueue runs */
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(20) == 0,
          "completes synchronously back to default layer 0");
    CHECK(chordis_engine_get_active_layer() == -1, "layer deactivated");
    CHECK((mock_active_layers_mask & (1u << 1)) == 0, "mock layer bit cleared");
    CHECK(mock_event_count == 0, "no LANG2 emitted by HOST_SYNC off");
    TEST_END();
}

static void test_host_sync_off_deferred_during_builtin_hold_tap(void) {
    TEST_BEGIN("host-sync: SOURCE 0 deferred during built-in TRK_HOLD and runs on release");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    static const struct chordis_hold_config ht_cfg = {
        .binding = { .behavior_dev = "kp", .param1 = 0xE3, .param2 = 0 },
        .tapping_term_ms = 200,
    };
    press_char_ht(KANA_SI, 10, 10, &ht_cfg);
    mock_advance_time(210);
    CHECK(chordis_is_hold_active(), "TRK_HOLD active");

    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 220, rsp);
    CHECK(rsp[4] == 0 && chordis_engine_get_active_layer() == 1 &&
              (rsp[5] & CHORDIS_SYNC_FLAG_PENDING_OFF) != 0,
          "deferred while TRK_HOLD active");
    CHECK(chordis_is_hold_active(), "hold binding NOT force-released");

    release_char(10, 250);
    mock_advance_time(250);
    CHECK(!chordis_is_hold_active(), "hold released naturally");
    CHECK(chordis_engine_get_active_layer() == -1, "layer deactivated after hold release");
    /* Exactly 2 events: BIND_PRESS + BIND_RELEASE of hold binding, no LANG2 */
    CHECK(mock_event_count == 2 &&
          mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "only hold press/release emitted, no kana or LANG2");
    TEST_END();
}

static void test_host_sync_off_deferred_during_release_retry(void) {
    TEST_BEGIN("host-sync: SOURCE 0 deferred during release-retry and runs on resume");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    struct zmk_behavior_binding dummy = { .behavior_dev = "kp", .param1 = 0xE0, .param2 = 0 };
    struct zmk_behavior_binding_event ev = { .position = 5, .timestamp = 10 };
    mock_binding_release_error = -EAGAIN;
    CHECK(chordis_binding_release_or_defer(&dummy, ev) < 0, "release deferred");
    CHECK(chordis_binding_release_pending(), "release retry pending");

    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 12, rsp);
    CHECK(rsp[4] == 0 && chordis_engine_get_active_layer() == 1 &&
              (rsp[5] & CHORDIS_SYNC_FLAG_PENDING_OFF) != 0,
          "deferred while binding release pending");

    mock_binding_release_error = 0;
    mock_advance_time(25); /* retry timer fires at 20ms and schedules pending_off */
    CHECK(!chordis_binding_release_pending(), "retry succeeded");
    CHECK(chordis_engine_get_active_layer() == -1, "layer deactivated after retry resume");
    TEST_END();
}

static void test_host_sync_auto_off_priority_over_host_sync(void) {
    TEST_BEGIN("host-sync: armed AUTO_OFF is not cancelled by SOURCE 1 or downgraded by SOURCE 0");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    mock_explicit_mods = MOD_LCTL;
    chordis_engine_arm_auto_off_for_test(1, 10);
    CHECK(chordis_engine_is_pending_off(), "AUTO_OFF armed");

    /* Host SOURCE 1 must NOT cancel AUTO_OFF */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 15, rsp);
    CHECK(chordis_engine_is_pending_off(), "SOURCE 1 must not cancel AUTO_OFF");

    /* Host SOURCE 0 must NOT downgrade AUTO_OFF to HOST_SYNC */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 18, rsp);

    /* Release modifier -> AUTO_OFF completes with LANG2 and updates USB slot to source 0 */
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(20) == 0, "AUTO_OFF completes to layer 0");
    CHECK(chordis_engine_get_active_layer() == -1, "layer deactivated");
    expect_raw_keycode(LANG2, "LANG2 from AUTO_OFF");
    TEST_END();
}

static void test_host_sync_pt_word_coordination(void) {
    TEST_BEGIN("host-sync: pt_word blocks SOURCE 0, skips pending OFF, and clears silently on switch");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    /* Simulate &cdis_pt_word active */
    chordis_passthrough_state_acquire();
    chordis_pt_word_state_acquire();

    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "ACK still returned while pt_word active");
    CHECK(rsp[4] == 0, "ACK reflects logical source_id=0");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_PT_WORD) != 0, "PT_WORD flag set");
    CHECK(chordis_engine_get_active_layer() == 1, "engine active_layer stays 1 while pt_word active");

    /* Endpoint switch silently clears pt_word without emitting LANG1 */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 20);
    CHECK(!chordis_is_pt_word_active(), "pt_word silently deactivated on endpoint switch");
    CHECK(!chordis_is_passthrough_behavior_active(), "passthrough refcount released");
    CHECK(chordis_engine_get_active_layer() == -1, "unmanaged BLE 0 reset OFF");
    CHECK(mock_event_count == 0, "no LANG1/LANG2 emitted");

    /* Pending HOST_SYNC OFF skipped if pt_word becomes active before completion */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 30);
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 35, rsp);
    mock_explicit_mods = MOD_LGUI;
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 40, rsp);
    CHECK(chordis_engine_is_pending_off(), "pending_off armed");
    chordis_passthrough_state_acquire();
    chordis_pt_word_state_acquire();
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(50) < 0,
          "deferred HOST_SYNC off skipped while pt_word active");
    CHECK(!chordis_engine_is_pending_off(), "pending_off cleared");
    CHECK(chordis_engine_get_active_layer() == 1, "layer stayed ON");
    chordis_pt_word_deactivate_silent();
    TEST_END();
}

static void test_host_sync_multi_host_and_disconnect(void) {
    TEST_BEGIN("host-sync: per-host memory, non-active isolation, endpoint switch, BYE/disconnect");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];

    /* USB active -> ON (source 1) */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(chordis_engine_get_active_layer() == 1, "USB ON");

    /* Non-active BLE 0 reports source 0 -> must NOT change USB layer */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 10, rsp);
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_ME) == 0, "BLE 0 is not active");
    CHECK(rsp[6] == (CHORDIS_SYNC_SENDER_BLE_BASE + 0), "BLE 0 sender code");
    CHECK(chordis_engine_get_active_layer() == 1, "USB layer unaffected by BLE 0");

    /* Non-active BLE 2 reports source 1 */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(2), 15, rsp);

    /* Switch to BLE 0 (known source 0) -> layer OFF */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 20);
    CHECK(chordis_engine_get_active_layer() == -1, "BLE 0 remembered OFF");

    /* Switch to BLE 2 (known source 1) -> layer ON */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(2), 30);
    CHECK(chordis_engine_get_active_layer() == 1, "BLE 2 remembered ON");

    /* Switch to BLE 1 (unmanaged) -> OFF reset */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 40);
    CHECK(chordis_engine_get_active_layer() == -1, "unmanaged BLE 1 resets OFF");

    /* Switch back to USB (remembered source 1) -> layer ON */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 50);
    CHECK(chordis_engine_get_active_layer() == 1, "USB restored ON");

    /* USB BYE clears helper_known (without changing current layer immediately) */
    sync_make_req(req, CHORDIS_SYNC_CMD_BYE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 60, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "BYE returns ACK");
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "USB helper_known cleared");

    /* BLE 2 disconnect clears its helper_known -> switching to BLE 2 resets OFF */
    chordis_host_sync_on_disconnect(chordis_sync_ep_ble(2));
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_ble(2)), "BLE 2 helper_known cleared");
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(2), 70);
    CHECK(chordis_engine_get_active_layer() == -1, "disconnected BLE 2 resets OFF");
    CHECK(mock_event_count == 0, "zero IME keycodes emitted across all sync switches");
    TEST_END();
}

static void test_host_sync_unknown_sender_ignored(void) {
    TEST_BEGIN("host-sync: unknown BLE sender (0xFF) does not modify any slot or layer");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 1);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(-1), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "ACK returned");
    CHECK(rsp[4] == 0, "active source_id unchanged");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_ME) == 0, "me=0");
    CHECK(rsp[6] == CHORDIS_SYNC_SENDER_UNKNOWN, "sender=0xFF");
    CHECK(chordis_engine_get_active_layer() == -1, "engine layer still OFF");
    TEST_END();
}

static void test_host_sync_local_toggle_updates_slot_and_clears_pending_off(void) {
    TEST_BEGIN("host-sync: local source switch clears pending_off and updates active slot memory");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* Mark USB helper known in source 0 state */
    sync_make_req(req, CHORDIS_SYNC_CMD_SOURCE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);

    /* Simulate local &cdis_src 1 while pending_off was armed */
    chordis_engine_arm_auto_off_for_test(1, 5);
    CHECK(chordis_engine_is_pending_off(), "pending_off armed");
    chordis_set_active_layer(1);
    chordis_set_current_source_id(1);
    chordis_notify_local_source_change(1);
    CHECK(!chordis_engine_is_pending_off(), "local &cdis_src clears pending_off");

    /* Switch away and back to USB -> USB remembers local source 1 */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 20);
    CHECK(chordis_engine_get_active_layer() == -1, "BLE 0 OFF");
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 30);
    CHECK(chordis_engine_get_active_layer() == 1, "USB restored local source 1");
    CHECK(chordis_host_sync_get_source_id() == 1, "USB source_id restored to 1");
    TEST_END();
}

static int test_state_event_count;
static struct chordis_state test_state_event_last;
static uint16_t test_state_event_last_changed;

static void test_state_event_recorder(const struct chordis_state *state,
                                      uint16_t changed) {
    test_state_event_count++;
    test_state_event_last = *state;
    test_state_event_last_changed = changed;
}

static void test_host_sync_suppress_layer_separates_ime_and_layer(void) {
    TEST_BEGIN("host-sync: SUPPRESS_LAYER syncs true source_id without activating source layers");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* SOURCE 1 + SUPPRESS_LAYER: layer stays OFF, but source_id=1 & ime_on=true & layer_suppressed=true */
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "ACK returned");
    CHECK(rsp[4] == 1, "ACK reports true source_id=1");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) != 0, "ACK reports layer_suppressed=1");
    CHECK(chordis_engine_get_active_layer() == -1, "engine layer inactive");
    CHECK(chordis_host_sync_get_source_id() == 1, "public API reports source_id=1");
    CHECK(chordis_host_sync_is_ime_on(), "public API reports ime_on=true");
    CHECK(chordis_host_sync_is_layer_suppressed(), "public API reports layer_suppressed=true");
    CHECK(chordis_engine_is_host_ime_on(), "engine mirrors host_ime_on=true");
    CHECK(chordis_engine_is_layer_suppressed(), "engine mirrors layer_suppressed=true");
    CHECK(test_state_event_count == 1 &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 0 &&
              test_state_event_last.ime_on &&
              test_state_event_last.layer_suppressed &&
              test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED |
                   CHORDIS_STATE_CHANGED_HELPER_KNOWN),
          "state_changed raised (1, layer=0, ime_on=true, suppressed=true, helper=true)");
    CHECK(mock_event_count == 0, "no LANG1/LANG2 emitted");

    /* Idempotent repeat must not re-fire state_changed */
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(test_state_event_count == 1, "idempotent repeat does not re-emit event");

    /* Unchecking suppress_layer while source 1 is active immediately activates layer (no LANG1) */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 30, rsp);
    CHECK(rsp[4] == 1, "ACK reports source_id=1");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) == 0, "ACK reports layer_suppressed=0");
    CHECK(chordis_engine_get_active_layer() == 1, "engine layer=1");
    CHECK(test_state_event_count == 2 &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 1 &&
              test_state_event_last.ime_on &&
              !test_state_event_last.layer_suppressed &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED),
          "state_changed raised (layer=1, suppressed=false)");
    CHECK(mock_event_count == 0, "no LANG1 emitted on unsuppress");

    /* Re-enabling suppress_layer while source 1 is active closes layer without LANG2, keeping source_id=1 */
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 40, rsp);
    CHECK(rsp[4] == 1, "true source_id remains 1");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) != 0, "layer_suppressed=1");
    CHECK(chordis_engine_get_active_layer() == -1, "engine layer inactive");
    CHECK(test_state_event_count == 3 &&
              test_state_event_last.active_layer == 0 &&
              test_state_event_last.layer_suppressed &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED),
          "state_changed raised (layer=0, suppressed=true)");
    CHECK(mock_event_count == 0, "no LANG2 emitted on suppress");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_host_sync_default_layer_auto_off_emits_lang2_only(void) {
    TEST_BEGIN("host-sync: default-layer AUTO_OFF (layer 0) taps LANG2 and updates source_id");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_engine_get_active_layer() == -1, "on default layer");
    CHECK(chordis_host_sync_is_ime_on(), "host IME is ON");
    CHECK(test_state_event_count == 1, "event 1 on SOURCE 1");

    /* Simulate Ctrl+X auto-off armed on default layer (layer=0) while Ctrl held */
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_arm_auto_off_for_test(0, 20);
    CHECK(chordis_engine_is_pending_off(), "default-layer AUTO_OFF armed");
    CHECK(test_state_event_count == 2 &&
              test_state_event_last.pending_off &&
              test_state_event_last_changed == CHORDIS_STATE_CHANGED_PENDING_OFF,
          "event 2 raised when pending_off armed");
    mock_advance_time(5);
    CHECK(mock_event_count == 0, "LANG2 deferred while modifier held");

    /* Release modifier -> workqueue completes default-layer AUTO_OFF */
    mock_explicit_mods = 0;
    chordis_engine_arm_auto_off_for_test(0, 30);
    mock_advance_time(5);
    CHECK(!chordis_engine_is_pending_off(), "pending_off cleared");
    CHECK(chordis_host_sync_get_source_id() == 0, "logical source_id reset to 0");
    CHECK(!chordis_host_sync_is_ime_on(), "logical ime_on cleared to false");
    CHECK(!chordis_engine_is_host_ime_on(), "engine host_ime_on cleared");
    CHECK(mock_layer_deactivate_count == 0, "default layer 0 is never deactivated");
    CHECK(mock_event_count == 2 &&
          mock_event_log[0].kind == MOCK_EVT_KEYCODE_PRESS &&
          mock_event_log[0].value == LANG2 &&
          mock_event_log[1].kind == MOCK_EVT_KEYCODE_RELEASE &&
          mock_event_log[1].value == LANG2,
          "LANG2 tapped once on default-layer AUTO_OFF");
    CHECK(test_state_event_count == 3 &&
              test_state_event_last.source_id == 0 &&
              !test_state_event_last.ime_on &&
              test_state_event_last.layer_suppressed &&
              !test_state_event_last.pending_off &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID | CHORDIS_STATE_CHANGED_PENDING_OFF),
          "state_changed raised (0, false, suppressed=true, pending_off=false)");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_host_sync_standalone_layerless_mode(void) {
    TEST_BEGIN("host-sync: standalone layer-less mode (no mapped layers) syncs source_id & events");
    chordis_sources_clear();
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    CHECK(chordis_host_sync_get_source_id() == 0, "initially source_id=0");
    CHECK(!chordis_host_sync_is_ime_on(), "initially ime_on=false");
    CHECK(chordis_host_sync_is_layer_suppressed(), "layer-less build reports layer_suppressed=true");

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* Even with flags=0, layer-less mode does not activate any layer */
    sync_make_source_req(req, 3, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "ACK returned");
    CHECK(rsp[4] == 3, "source_id=3 in ACK");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) != 0, "layer_suppressed=1 in ACK");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS) != 0, "no_source_layers=1 in ACK");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_SOURCE_REGISTERED) == 0, "unregistered source 3 in layer-less mode");
    CHECK(rsp[7] == 0, "active_layer=0 in layer-less mode");
    CHECK(chordis_engine_get_active_layer() == -1, "engine active layer remains -1");
    CHECK(chordis_host_sync_get_source_id() == 3, "source_id=3");
    CHECK(chordis_host_sync_is_ime_on(), "ime_on=true for source 3");
    CHECK(test_state_event_count == 1 &&
              test_state_event_last.source_id == 3 &&
              test_state_event_last.ime_on &&
              test_state_event_last.layer_suppressed &&
              test_state_event_last.no_source_layers &&
              !test_state_event_last.source_registered &&
              test_state_event_last.helper_known,
          "state_changed raised (3, ime_on=true, suppressed=true, no_layers=true, helper=true)");

    /* SOURCE 0 clears ime_on and counts as registered baseline */
    sync_make_source_req(req, 0, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_SOURCE_REGISTERED) != 0, "source 0 always registered");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS) != 0, "no_source_layers remains 1");
    CHECK(rsp[7] == 0, "active_layer=0 on source 0");
    CHECK(chordis_host_sync_get_source_id() == 0 && !chordis_host_sync_is_ime_on(), "source 0 -> ime_on=false");
    CHECK(test_state_event_count == 2 &&
              test_state_event_last.source_id == 0 &&
              !test_state_event_last.ime_on &&
              test_state_event_last.source_registered &&
              test_state_event_last.layer_suppressed,
          "state_changed raised (0, ime_on=false, registered=true, suppressed=true)");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_host_sync_multi_host_preserves_suppress_per_slot(void) {
    TEST_BEGIN("host-sync: multi-host slots remember source_id and suppress_layer independently");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* USB: source 1 + suppressed (normal layout) */
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_engine_get_active_layer() == -1 && chordis_host_sync_is_ime_on(),
          "USB: layer OFF, ime_on=true");

    /* BLE 0 (background): source 1 + unsuppressed (Chordis layout) */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 20, rsp);
    CHECK(chordis_engine_get_active_layer() == -1, "background BLE 0 does not change USB layer");

    /* Switch active to BLE 0 -> source 1 layer immediately activates */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 30);
    CHECK(chordis_engine_get_active_layer() == 1, "BLE 0 activates layer 1");
    CHECK(chordis_host_sync_is_ime_on() && !chordis_host_sync_is_layer_suppressed(),
          "BLE 0: ime_on=true, suppressed=false");

    /* Switch back to USB -> layer deactivates (no LANG2), source 1 stays, suppressed=true */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 40);
    CHECK(chordis_engine_get_active_layer() == -1, "USB deactivates layer 1");
    CHECK(chordis_host_sync_get_source_id() == 1 && chordis_host_sync_is_ime_on() &&
              chordis_host_sync_is_layer_suppressed(),
          "USB restored: source_id=1, ime_on=true, suppressed=true");
    CHECK(mock_event_count == 0, "zero LANG1/LANG2 emitted across endpoint switches");
    TEST_END();
}

static void test_host_sync_multi_source_layer_mapping(void) {
    TEST_BEGIN("host-sync v2: unified multi-source layers, deferred A->B switch, and unmapped 0xFF");
    const struct chordis_input_source sources[] = {
        { .source_id = 0, .layer = 0, .keycode = LANG2 },
        { .source_id = 1, .layer = 1, .keycode = LANG1 }, /* Hiragana -> layer 1 */
        { .source_id = 2, .layer = 1, .keycode = 0 },     /* Katakana -> layer 1 */
        { .source_id = 3, .layer = 2, .keycode = 0 },     /* Korean / 2nd layout -> layer 2 */
    };
    chordis_sources_set(sources, 4);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];

    /* source 1 (Hiragana) -> layer 1 active */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[4] == 1 && chordis_engine_get_active_layer() == 1, "source 1 -> layer 1");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_SOURCE_REGISTERED) != 0 &&
          (rsp[5] & CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS) == 0 &&
          rsp[7] == 1,
          "ACK reports source 1 registered and active_layer=1");
    CHECK((mock_active_layers_mask & (1u << 1)) != 0 && (mock_active_layers_mask & (1u << 2)) == 0,
          "only layer 1 active");
    CHECK(test_state_event_count == 1 && test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 1 && test_state_event_last.ime_on,
          "event raised for source 1");

    /* source 2 (Katakana) -> stays on layer 1, still raises event because source_id changed */
    sync_make_source_req(req, 2, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(rsp[4] == 2 && chordis_engine_get_active_layer() == 1, "source 2 -> layer 1");
    CHECK(test_state_event_count == 2 && test_state_event_last.source_id == 2 &&
              test_state_event_last.active_layer == 1 && test_state_event_last.ime_on &&
              test_state_event_last_changed == CHORDIS_STATE_CHANGED_SOURCE_ID,
          "event raised for 1 -> 2 transition (only SOURCE_ID changed)");

    /* source 3 -> atomically switches from layer 1 to layer 2 */
    sync_make_source_req(req, 3, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 30, rsp);
    CHECK(rsp[4] == 3 && chordis_engine_get_active_layer() == 2, "source 3 -> active layer 2");
    CHECK((mock_active_layers_mask & (1u << 1)) == 0 && (mock_active_layers_mask & (1u << 2)) != 0,
          "only layer 2 active");
    CHECK(chordis_host_sync_get_source_id() == 3 && chordis_host_sync_is_ime_on(),
          "source 3 reports ime_on=true");
    CHECK(test_state_event_count == 3 && test_state_event_last.source_id == 3 &&
              test_state_event_last.active_layer == 2 &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID | CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "event raised for source 3 (SOURCE_ID + ACTIVE_LAYER)");

    /* SUPPRESS_LAYER closes layer 2 while preserving source_id=3 */
    sync_make_source_req(req, 3, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 40, rsp);
    CHECK(chordis_engine_get_active_layer() == -1 && (mock_active_layers_mask & (1u << 2)) == 0,
          "SUPPRESS_LAYER closes layer 2");
    CHECK(rsp[4] == 3 && (rsp[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) != 0,
          "source 3 preserved under suppression");

    /* Unsuppress restores layer 2 */
    sync_make_source_req(req, 3, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 50, rsp);
    CHECK(chordis_engine_get_active_layer() == 2 && (mock_active_layers_mask & (1u << 2)) != 0,
          "unsuppress restores layer 2");

    /* Unmapped source (0xFF) -> closes layer 2 and reports ime_on=false, source_registered=0 */
    sync_make_source_req(req, CHORDIS_SYNC_SOURCE_UNMAPPED, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 60, rsp);
    CHECK(rsp[4] == CHORDIS_SYNC_SOURCE_UNMAPPED, "ACK reports 0xFF");
    CHECK((rsp[5] & CHORDIS_SYNC_FLAG_SOURCE_REGISTERED) == 0 && rsp[7] == 0,
          "0xFF reports source_registered=0 and active_layer=0");
    CHECK(chordis_engine_get_active_layer() == -1 &&
              (mock_active_layers_mask & ((1u << 1) | (1u << 2))) == 0,
          "all mapped layers closed on 0xFF");
    CHECK(!chordis_host_sync_is_ime_on(), "unmapped source reports ime_on=false");

    /* Unregistered numeric source (4) -> closes layers, reports source_registered=0, active_layer=0 */
    sync_make_source_req(req, 4, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 65, rsp);
    CHECK(rsp[4] == 4 &&
          (rsp[5] & CHORDIS_SYNC_FLAG_SOURCE_REGISTERED) == 0 &&
          (rsp[5] & CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS) == 0 &&
          rsp[7] == 0,
          "unregistered source 4 detectable via ACK flags and active_layer=0");

    /* Deferred layer 1 -> layer 2 transition while modifier held (no overlap!) */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 70, rsp);
    CHECK(chordis_engine_get_active_layer() == 1, "back on layer 1");
    mock_explicit_mods = MOD_LCTL;
    sync_make_source_req(req, 3, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 80, rsp);
    CHECK(chordis_engine_is_pending_off(), "layer 1 -> 2 deferred while mod held");
    CHECK((mock_active_layers_mask & (1u << 1)) != 0 && (mock_active_layers_mask & (1u << 2)) == 0,
          "no overlap: stays on layer 1 until mod release");
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(90) == 2,
          "completes synchronously into destination layer 2");
    CHECK(chordis_engine_get_active_layer() == 2 &&
              (mock_active_layers_mask & (1u << 1)) == 0 &&
              (mock_active_layers_mask & (1u << 2)) != 0,
          "layer 1 deactivated and layer 2 activated atomically");

    /* Multi-host isolation: BLE 0 remembers source 2 (layer 1), USB remembers source 3 (layer 2) */
    sync_make_source_req(req, 2, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 100, rsp);
    CHECK(chordis_engine_get_active_layer() == 2, "USB layer 2 unaffected by background BLE 0");

    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 110);
    CHECK(chordis_host_sync_get_source_id() == 2 && chordis_engine_get_active_layer() == 1,
          "BLE 0 restores source 2 -> layer 1");
    CHECK((mock_active_layers_mask & (1u << 2)) == 0, "USB layer 2 deactivated");

    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 120);
    CHECK(chordis_host_sync_get_source_id() == 3 && chordis_engine_get_active_layer() == 2,
          "USB restores source 3 -> layer 2");
    CHECK((mock_active_layers_mask & (1u << 1)) == 0 && (mock_active_layers_mask & (1u << 2)) != 0,
          "only USB layer 2 active");

    /* Unmanaged BLE 1 resets everything to source 0 (default layer) */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 130);
    CHECK(chordis_host_sync_get_source_id() == 0 && chordis_engine_get_active_layer() == -1,
          "unmanaged host resets to source 0");
    CHECK((mock_active_layers_mask & ((1u << 1) | (1u << 2))) == 0,
          "all layers closed on unmanaged host");
    CHECK(mock_event_count == 0, "zero IME keycodes emitted");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_state_event_helper_known_deferred_endpoint_and_pack_flags(void) {
    TEST_BEGIN("state-event: helper_known, deferred transition, endpoint, probe timeout, pack_flags");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    struct chordis_state st;
    chordis_get_state(&st);
    CHECK(st.source_id == 0 && st.active_layer == 0 && st.endpoint == CDIS_EP_USB &&
              !st.ime_on && !st.layer_suppressed && !st.helper_known &&
              !st.pt_word && !st.pending_off && st.source_registered && !st.no_source_layers,
          "initial snapshot matches USB baseline");
    CHECK(chordis_state_pack_flags(&st) == CHORDIS_STATE_FLAG_SOURCE_REGISTERED,
          "initial packed flags = SOURCE_REGISTERED only");

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* Pure QUERY must not change helper_known or emit an event */
    memset(req, 0, sizeof(req));
    req[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    req[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    req[2] = CHORDIS_HOST_SYNC_VERSION;
    req[3] = CHORDIS_SYNC_CMD_QUERY;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 5, rsp);
    CHECK(test_state_event_count == 0, "QUERY does not emit state_changed");

    /* SOURCE 1 on USB -> helper_known + source_id + active_layer in 1 event */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(test_state_event_count == 1 &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 1 &&
              test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_HELPER_KNOWN),
          "SOURCE 1 emits SOURCE_ID | ACTIVE_LAYER | HELPER_KNOWN");

    /* Deferred HOST_SYNC off while modifier held: emits SOURCE_ID | PENDING_OFF, active_layer stays 1 */
    mock_explicit_mods = MOD_LCTL;
    sync_make_source_req(req, 0, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(test_state_event_count == 2 &&
              test_state_event_last.source_id == 0 &&
              test_state_event_last.active_layer == 1 &&
              test_state_event_last.pending_off &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID | CHORDIS_STATE_CHANGED_PENDING_OFF),
          "deferred off emits SOURCE_ID | PENDING_OFF while layer stays 1");
    CHECK((chordis_state_pack_flags(&test_state_event_last) &
           (CHORDIS_STATE_FLAG_HELPER_KNOWN | CHORDIS_STATE_FLAG_PENDING_OFF |
            CHORDIS_STATE_FLAG_SOURCE_REGISTERED)) ==
              (CHORDIS_STATE_FLAG_HELPER_KNOWN | CHORDIS_STATE_FLAG_PENDING_OFF |
               CHORDIS_STATE_FLAG_SOURCE_REGISTERED),
          "pack_flags includes HELPER_KNOWN | PENDING_OFF | SOURCE_REGISTERED");

    /* Releasing modifier completes deferred HOST_SYNC off: emits ACTIVE_LAYER | PENDING_OFF */
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(30) == 0,
          "deferred off completed synchronously");
    CHECK(test_state_event_count == 3 &&
              test_state_event_last.active_layer == 0 &&
              !test_state_event_last.pending_off &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER | CHORDIS_STATE_CHANGED_PENDING_OFF),
          "deferred completion emits ACTIVE_LAYER | PENDING_OFF");

    /* Background BLE 1 SOURCE does not emit event on active USB */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 40, rsp);
    CHECK(test_state_event_count == 3, "background BLE 1 update does not emit event");

    /* Non-active BLE 2 disconnect does not emit event */
    chordis_host_sync_on_disconnect(chordis_sync_ep_ble(2));
    CHECK(test_state_event_count == 3, "non-active disconnect does not emit event");

    /* Switch active endpoint to BLE 1 -> ENDPOINT | SOURCE_ID | ACTIVE_LAYER */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 50);
    CHECK(test_state_event_count == 4 &&
              test_state_event_last.endpoint == CDIS_EP_BLE(1) &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 1 &&
              test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ENDPOINT |
                   CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "switch to known BLE 1 emits ENDPOINT | SOURCE_ID | ACTIVE_LAYER");

    /* Probe timeout on BLE 1 drops helper_known and resets source/layer in one event */
    mock_advance_time(CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS + 10);
    CHECK(test_state_event_count == 5 &&
              !test_state_event_last.helper_known &&
              test_state_event_last.source_id == 0 &&
              test_state_event_last.active_layer == 0 &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_HELPER_KNOWN),
          "probe timeout emits SOURCE_ID | ACTIVE_LAYER | HELPER_KNOWN");

    /* Switch back to USB (helper_known=true) -> CMD_BYE drops helper_known */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 700);
    CHECK(test_state_event_count == 6 &&
              test_state_event_last.endpoint == CDIS_EP_USB &&
              test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ENDPOINT | CHORDIS_STATE_CHANGED_HELPER_KNOWN),
          "switch back to USB emits ENDPOINT | HELPER_KNOWN");

    memset(req, 0, sizeof(req));
    req[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    req[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    req[2] = CHORDIS_HOST_SYNC_VERSION;
    req[3] = CHORDIS_SYNC_CMD_BYE;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 710, rsp);
    CHECK(test_state_event_count == 7 &&
              !test_state_event_last.helper_known &&
              test_state_event_last_changed == CHORDIS_STATE_CHANGED_HELPER_KNOWN,
          "CMD_BYE on active USB emits HELPER_KNOWN=false");

    /* Standalone (no host_sync callbacks registered) still emits state_changed */
    chordis_register_local_source_change_cb(NULL);
    chordis_register_local_src_pressed_cb(NULL);
    chordis_register_local_layer_change_cb(NULL);
    chordis_set_active_layer(1);
    chordis_set_current_source_id(1);
    chordis_notify_local_src_pressed(1, 720);
    CHECK(test_state_event_count == 8 &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 1 &&
              test_state_event_last.ime_on &&
              !test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID | CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "standalone local source switch emits SOURCE_ID | ACTIVE_LAYER without host_sync");

    chordis_slot_set_suppress_layer(CDIS_EP_SLOT_USB, true);
    chordis_clear_active_layer();
    chordis_notify_local_layer_change(true, 730);
    CHECK(test_state_event_count == 9 &&
              test_state_event_last.source_id == 1 &&
              test_state_event_last.active_layer == 0 &&
              test_state_event_last.layer_suppressed &&
              !test_state_event_last.helper_known &&
              test_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER | CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED),
          "standalone local layer suppress emits ACTIVE_LAYER | LAYER_SUPPRESSED");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

/* ── Host Sync v3: profiles, bidirectional EVT, on-demand liveness probe ── */

static int test_sent_evt_count;
static struct chordis_sync_endpoint test_sent_evt_last_target;
static uint8_t test_sent_evt_last_report[CHORDIS_HOST_SYNC_REPORT_SIZE];

static void test_evt_recorder(struct chordis_sync_endpoint target,
                              const uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    test_sent_evt_count++;
    test_sent_evt_last_target = target;
    memcpy(test_sent_evt_last_report, evt, CHORDIS_HOST_SYNC_REPORT_SIZE);
}

static void test_host_sync_v3_rejects_v2_packets(void) {
    TEST_BEGIN("host-sync v4: rejects v1, v2, and v3 packets with ERR_BAD_HEADER");
    chordis_host_sync_init();
    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE] = { 'C', 'S', 0x03, CHORDIS_SYNC_CMD_QUERY };
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];

    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[0] == 'C' && rsp[1] == 'S' &&
          rsp[2] == CHORDIS_HOST_SYNC_VERSION &&
          rsp[3] == CHORDIS_SYNC_RSP_ERR &&
          rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "v3 QUERY rejected with v4 ERR_BAD_HEADER");

    req[2] = 0x02;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 15, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "v2 QUERY rejected with ERR_BAD_HEADER");

    req[2] = 0x01;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "v1 QUERY rejected with ERR_BAD_HEADER");
    TEST_END();
}

static void test_host_sync_v4_dynamic_profiles_labels_and_evt(void) {
    TEST_BEGIN("host-sync v4: dynamic USB/BLE profile switch, GET_PROFILE labels, EVT & timeout");
    struct chordis_input_profile profiles[3];
    memset(profiles, 0, sizeof(profiles));

    /* Profile 0 (id=0): USB default, "Mac Naginata" (12B -> 1 chunk), source 1 -> layer 1 */
    profiles[0].profile_id = 0;
    profiles[0].label = "Mac Naginata";
    profiles[0].endpoint_mask = (1u << CDIS_EP_SLOT_USB);
    profiles[0].sources[0] = (struct chordis_input_source){ .source_id = 0, .layer = 0, .keycode = LANG2 };
    profiles[0].sources[1] = (struct chordis_input_source){ .source_id = 1, .layer = 1, .keycode = LANG1 };
    profiles[0].source_count = 2;

    /* Profile 1 (id=4): BLE#1 default, 20B label -> 2 chunks, source 1 -> layer 2 */
    profiles[1].profile_id = 4;
    profiles[1].label = "Win NICOLA (Desktop)";
    profiles[1].endpoint_mask = (1u << CDIS_EP_SLOT_BLE(1));
    profiles[1].sources[0] = (struct chordis_input_source){ .source_id = 0, .layer = 0, .keycode = LC(E) };
    profiles[1].sources[1] = (struct chordis_input_source){ .source_id = 1, .layer = 2, .keycode = LC(J) };
    profiles[1].source_count = 2;

    /* Profile 2 (id=7): Fallback, suppress-layer-default, layerless */
    profiles[2].profile_id = 7;
    profiles[2].label = "Plain";
    profiles[2].is_default = true;
    profiles[2].suppress_layer_default = true;
    profiles[2].sources[0] = (struct chordis_input_source){ .source_id = 0, .layer = 0, .keycode = LANG2 };
    profiles[2].source_count = 1;

    chordis_profiles_set(profiles, 3);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_sent_evt_count = 0;
    chordis_host_sync_register_send_evt_cb(test_evt_recorder);
    test_state_event_count = 0;
    chordis_state_register_event_cb_for_test(test_state_event_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE];
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];

    /* 1. QUERY reports active profile_id=0, profile_count=3, not overridden */
    sync_make_req(req, CHORDIS_SYNC_CMD_QUERY, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[8] == 0 && rsp[9] == 3 &&
              (rsp[10] & CHORDIS_SYNC_FLAG2_PROFILE_IS_OVERRIDE) == 0,
          "QUERY reports profile_id=0, count=3, override=0");

    /* 2. GET_PROFILE index=0 chunk=0 -> "Mac Naginata" in 1 chunk (has_more=0) */
    sync_make_req(req, CHORDIS_SYNC_CMD_GET_PROFILE, 0);
    req[5] = 0;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 15, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_PROFILE && rsp[4] == 0 && rsp[5] == 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_IS_ENDPOINT_DEFAULT) != 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_IS_ACTIVE) != 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_HAS_ANY_LAYER) != 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_HAS_MORE) == 0 &&
              rsp[7] == 12 && memcmp(&rsp[8], "Mac Naginata", 12) == 0,
          "GET_PROFILE[0] returns full 12B label in single chunk");

    /* 3. GET_PROFILE index=1 chunk=0 & chunk=1 -> 20B label across 2 chunks */
    sync_make_req(req, CHORDIS_SYNC_CMD_GET_PROFILE, 1);
    req[5] = 0;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 16, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_PROFILE && rsp[5] == 4 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_HAS_MORE) != 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_CHUNK_1) == 0 &&
              rsp[7] == 12 && memcmp(&rsp[8], "Win NICOLA (", 12) == 0,
          "GET_PROFILE[1] chunk 0 returns first 12B with has_more=1");
    req[5] = 1;
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 17, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_PROFILE && rsp[5] == 4 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_HAS_MORE) == 0 &&
              (rsp[6] & CHORDIS_SYNC_PROF_FLAG_CHUNK_1) != 0 &&
              rsp[7] == 8 && memcmp(&rsp[8], "Desktop)", 8) == 0,
          "GET_PROFILE[1] chunk 1 returns remaining 8B");

    /* Out-of-range GET_PROFILE returns ERR_BAD_ARG */
    sync_make_req(req, CHORDIS_SYNC_CMD_GET_PROFILE, 3);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 18, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_ARG,
          "GET_PROFILE out-of-range index returns ERR_BAD_ARG");

    /* 4. SOURCE 1 on USB activates layer 1; SET_PROFILE 4 switches USB to layer 2 while keeping suppress=false */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 20, rsp);
    CHECK(chordis_engine_get_active_layer() == 1 && rsp[8] == 0, "USB source 1 -> layer 1 on profile 0");

    sync_make_req(req, CHORDIS_SYNC_CMD_SET_PROFILE, 4);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 30, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[8] == 4 &&
              (rsp[10] & CHORDIS_SYNC_FLAG2_PROFILE_IS_OVERRIDE) != 0 &&
              rsp[7] == 2 && chordis_engine_get_active_layer() == 2,
          "SET_PROFILE 4 dynamically switches USB to profile 4 -> layer 2");
    CHECK(test_state_event_last.profile_id == 4 &&
              test_state_event_last.active_layer == 2 &&
              (test_state_event_last_changed &
               (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER)) ==
                  (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "state_changed reports PROFILE | ACTIVE_LAYER");

    /* Invalid SET_PROFILE returns ERR_BAD_ARG without altering active profile */
    sync_make_req(req, CHORDIS_SYNC_CMD_SET_PROFILE, 99);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 35, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_ARG &&
              chordis_slot_get_profile_id(CDIS_EP_SLOT_USB) == 4,
          "unknown profile_id returns ERR_BAD_ARG");

    /* 5. Dynamic switch on BLE#1 (even while background): set BLE#1 to profile 0 */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 40, rsp);
    sync_make_req(req, CHORDIS_SYNC_CMD_SET_PROFILE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 45, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[8] == 0 &&
              (rsp[10] & CHORDIS_SYNC_FLAG2_PROFILE_IS_OVERRIDE) != 0,
          "background BLE#1 SET_PROFILE 0 updates BLE#1 slot only");
    CHECK(chordis_engine_get_active_layer() == 2, "active USB layer 2 unaffected");

    /* Switch active endpoint to BLE#1 -> restores BLE#1 overridden profile 0 (layer 1) */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 50);
    CHECK(chordis_slot_get_profile_id(CDIS_EP_SLOT_BLE(1)) == 0 &&
              chordis_engine_get_active_layer() == 1,
          "switching to BLE#1 applies its overridden profile 0 -> layer 1");

    /* Reply to endpoint probe so BLE#1 remains helper_known */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 60, rsp);

    /* 6. Local &cdis_prof notification emits EVT(SYNC_REQ, PROFILE_CHANGED) & preserves override on timeout */
    test_sent_evt_count = 0;
    CHECK(chordis_slot_set_profile_by_id(CDIS_EP_SLOT_BLE(1), 4), "switch BLE#1 back to profile 4");
    chordis_set_active_layer(2);
    chordis_notify_local_profile_change(4, 70);
    CHECK(test_sent_evt_count == 1 &&
              test_sent_evt_last_report[3] == CHORDIS_SYNC_RSP_EVT &&
              (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_SYNC_REQ) != 0 &&
              (test_sent_evt_last_report[10] & CHORDIS_SYNC_FLAG2_PROFILE_CHANGED) != 0 &&
              test_sent_evt_last_report[8] == 4,
          "local profile change emits EVT(SYNC_REQ, PROFILE_CHANGED, profile_id=4)");

    /* Timeout drops helper_known but preserves chosen profile */
    mock_advance_time(CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS + 10);
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_ble(1)) &&
              chordis_slot_get_profile_id(CDIS_EP_SLOT_BLE(1)) == 4,
          "local profile probe timeout preserves user profile selection");

    /* 7. Switch back to USB and verify CMD_SET_PROFILE(0xFF) resets to USB default profile 0 */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 700);
    CHECK(chordis_slot_get_profile_id(CDIS_EP_SLOT_USB) == 4 &&
              chordis_engine_get_active_layer() == 2,
          "USB retains overridden profile 4");
    sync_make_req(req, CHORDIS_SYNC_CMD_SET_PROFILE, CHORDIS_SYNC_PROFILE_NONE);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 710, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK && rsp[8] == 0 &&
              (rsp[10] & CHORDIS_SYNC_FLAG2_PROFILE_IS_OVERRIDE) == 0 &&
              chordis_engine_get_active_layer() == 1,
          "SET_PROFILE(0xFF) resets USB to default profile 0 -> layer 1");

    /* 8. CMD_BYE resets overridden profile back to DT default */
    sync_make_req(req, CHORDIS_SYNC_CMD_SET_PROFILE, 4);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 720, rsp);
    CHECK(chordis_slot_get_profile_id(CDIS_EP_SLOT_USB) == 4, "USB overridden to 4");
    sync_make_req(req, CHORDIS_SYNC_CMD_BYE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 730, rsp);
    CHECK(chordis_slot_get_profile_id(CDIS_EP_SLOT_USB) == 0 &&
              !chordis_slot_is_profile_overridden(CDIS_EP_SLOT_USB),
          "CMD_BYE resets USB profile override to DT default");

    chordis_host_sync_register_send_evt_cb(NULL);
    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_host_sync_v3_per_endpoint_profiles_and_defaults(void) {
    TEST_BEGIN("host-sync v3: per-endpoint profiles, suppress-layer-default, and BYE reset");
    struct chordis_input_profile profiles[3];
    memset(profiles, 0, sizeof(profiles));

    /* Profile 0: USB + BLE#0 (macOS: layer 1, LANG2/LANG1) */
    profiles[0].endpoint_mask = (1u << CDIS_EP_SLOT_USB) | (1u << CDIS_EP_SLOT_BLE(0));
    profiles[0].is_default = false;
    profiles[0].suppress_layer_default = false;
    profiles[0].source_count = 2;
    profiles[0].sources[0] = (struct chordis_input_source){ 0, 0, LANG2 };
    profiles[0].sources[1] = (struct chordis_input_source){ 1, 1, LANG1 };

    /* Profile 1: BLE#1 (Windows: layer 3, keycode LC(E)/LC(J)) */
    profiles[1].endpoint_mask = (1u << CDIS_EP_SLOT_BLE(1));
    profiles[1].is_default = false;
    profiles[1].suppress_layer_default = false;
    profiles[1].source_count = 2;
    profiles[1].sources[0] = (struct chordis_input_source){ 0, 0, LC(E) };
    profiles[1].sources[1] = (struct chordis_input_source){ 1, 3, LC(J) };

    /* Profile 2: Default fallback (suppress-layer-default = true, layer 2) */
    profiles[2].endpoint_mask = 0;
    profiles[2].is_default = true;
    profiles[2].suppress_layer_default = true;
    profiles[2].source_count = 2;
    profiles[2].sources[0] = (struct chordis_input_source){ 0, 0, LANG2 };
    profiles[2].sources[1] = (struct chordis_input_source){ 1, 2, LANG1 };

    chordis_profiles_set(profiles, 3);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    CHECK(chordis_source_layer_for_id(1) == 1 && chordis_source_keycode_for_id(1) == LANG1,
          "USB uses macOS profile");
    CHECK(!chordis_host_sync_is_layer_suppressed(), "USB starts unsuppressed");

    /* Switch to BLE#1 -> Windows profile */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 10);
    CHECK(chordis_source_layer_for_id(1) == 3 && chordis_source_keycode_for_id(1) == LC(J),
          "BLE#1 uses Windows profile");
    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 20, rsp);
    CHECK(chordis_engine_get_active_layer() == 3 && rsp[7] == 3,
          "BLE#1 SOURCE 1 activates Windows layer 3");

    /* Switch to BLE#2 -> fallback default profile (suppress-layer-default = true) */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(2), 30);
    CHECK(chordis_source_layer_for_id(1) == 2, "BLE#2 uses default fallback profile");
    CHECK(chordis_host_sync_is_layer_suppressed(), "BLE#2 starts suppressed by DTS default");
    CHECK(chordis_engine_get_active_layer() == -1, "layer 3 closed on switch");

    /* Bridge on BLE#2 explicitly enables layer (SUPPRESS_LAYER=0) -> activates layer 2 */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(2), 40, rsp);
    CHECK(!chordis_host_sync_is_layer_suppressed() && chordis_engine_get_active_layer() == 2,
          "bridge on BLE#2 activates layer 2");

    /* BYE on BLE#2 resets suppress_layer to profile default (true) and closes layer 2 */
    sync_make_req(req, CHORDIS_SYNC_CMD_BYE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(2), 50, rsp);
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_ble(2)), "helper_known cleared on BYE");
    CHECK(chordis_host_sync_is_layer_suppressed(), "BLE#2 reset to DTS suppress default=true");
    CHECK(chordis_engine_get_active_layer() == -1, "layer 2 closed when reset to suppress=true");

    TEST_END();
}

static void test_host_sync_v3_probe_local_src_reply_and_timeout(void) {
    TEST_BEGIN("host-sync v3: &cdis_src EVT(SYNC_REQ) reply cancels probe; 500ms timeout recovers");
    const struct chordis_input_source sources[] = {
        { .source_id = 0, .layer = 0, .keycode = LANG2 },
        { .source_id = 1, .layer = 1, .keycode = LANG1 },
    };
    chordis_sources_set(sources, 2);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_sent_evt_count = 0;
    chordis_host_sync_register_send_evt_cb(test_evt_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* Bridge connects with SUPPRESS_LAYER=1 (default layout mode) */
    sync_make_source_req(req, 0, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "helper_known=true");
    CHECK(chordis_host_sync_is_layer_suppressed(), "suppressed=true");

    /* Case A: User presses &cdis_src 1 while bridge is alive -> EVT(SYNC_REQ) sent */
    chordis_set_current_source_id(1);
    chordis_notify_local_src_pressed(1, 100);
    CHECK(test_sent_evt_count == 1, "EVT sent on &cdis_src");
    CHECK(test_sent_evt_last_report[2] == CHORDIS_HOST_SYNC_VERSION &&
          test_sent_evt_last_report[3] == CHORDIS_SYNC_RSP_EVT &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_SYNC_REQ) != 0 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_LAYER_MODE_CHANGED) == 0,
          "EVT has SYNC_REQ flag only");

    /* Bridge replies within 500ms with SOURCE(1, SUPPRESS_LAYER=1) -> cancels probe */
    mock_advance_time(300);
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 300, rsp);
    mock_advance_time(1000);
    CHECK(chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "probe cancelled; helper still known");
    CHECK(chordis_host_sync_is_layer_suppressed(), "still suppressed without flicker");
    CHECK(chordis_engine_get_active_layer() == -1, "layer stayed closed");

    /* Case B: Bridge crashes; user presses &cdis_src 1 -> 500ms timeout recovers to standalone */
    test_sent_evt_count = 0;
    mock_advance_time(1100);
    chordis_set_current_source_id(1);
    chordis_notify_local_src_pressed(1, 1100);
    CHECK(test_sent_evt_count == 1, "EVT sent on second &cdis_src");
    mock_advance_time(1500); /* 400ms elapsed -> not yet timed out */
    CHECK(chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "still waiting at 400ms");

    mock_advance_time(1700); /* >500ms elapsed -> timeout fires */
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "helper_known cleared on timeout");
    CHECK(!chordis_host_sync_is_layer_suppressed(), "suppress_layer reset to DTS default (false)");
    CHECK(chordis_engine_get_active_layer() == 1 && (mock_active_layers_mask & (1u << 1)) != 0,
          "requested source 1 layer activated on timeout recovery");
    CHECK(chordis_host_sync_get_source_id() == 1, "logical source_id preserved as 1");

    chordis_host_sync_register_send_evt_cb(NULL);
    TEST_END();
}

static void test_host_sync_v3_probe_local_layer_preserves_user_choice(void) {
    TEST_BEGIN("host-sync v3: &cdis_layer emits LAYER_MODE_CHANGED and keeps user choice on timeout");
    struct chordis_input_profile profiles[2];
    memset(profiles, 0, sizeof(profiles));
    /* USB: suppress_layer_default = false */
    profiles[0].endpoint_mask = (1u << CDIS_EP_SLOT_USB);
    profiles[0].suppress_layer_default = false;
    profiles[0].source_count = 2;
    profiles[0].sources[0] = (struct chordis_input_source){ 0, 0, LANG2 };
    profiles[0].sources[1] = (struct chordis_input_source){ 1, 1, LANG1 };
    /* BLE#0: suppress_layer_default = true */
    profiles[1].endpoint_mask = (1u << CDIS_EP_SLOT_BLE(0));
    profiles[1].suppress_layer_default = true;
    profiles[1].source_count = 2;
    profiles[1].sources[0] = (struct chordis_input_source){ 0, 0, LANG2 };
    profiles[1].sources[1] = (struct chordis_input_source){ 1, 2, LANG1 };

    chordis_profiles_set(profiles, 2);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_sent_evt_count = 0;
    chordis_host_sync_register_send_evt_cb(test_evt_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* USB connected to bridge with suppress=false */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_engine_get_active_layer() == 1, "USB layer 1 active");

    /* Bridge dies silently; user presses &cdis_layer DISABLE (suppress=true) */
    chordis_slot_set_suppress_layer(CDIS_EP_SLOT_USB, true);
    chordis_engine_sync_switch_layer(0, 100);
    chordis_notify_local_layer_change(true, 100);
    CHECK(test_sent_evt_count == 1, "EVT sent on &cdis_layer");
    CHECK((test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_SYNC_REQ) != 0 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_LAYER_MODE_CHANGED) != 0 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) != 0,
          "EVT carries SYNC_REQ | LAYER_MODE_CHANGED | LAYER_SUPPRESSED");

    /* Timeout fires after 500ms -> helper_known=false, user's DISABLE (true) is preserved! */
    mock_advance_time(700);
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()), "USB helper_known cleared");
    CHECK(chordis_host_sync_is_layer_suppressed(), "user DISABLE preserved (not snapped back to false)");

    /* Now check inverse on BLE#0 (DTS default = true): bridge dies, user presses ENABLE (false) */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 800);
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 810, rsp);
    CHECK(chordis_host_sync_is_layer_suppressed(), "BLE#0 suppressed");

    test_sent_evt_count = 0;
    chordis_slot_set_suppress_layer(CDIS_EP_SLOT_BLE(0), false);
    chordis_engine_sync_switch_layer(2, 900);
    chordis_notify_local_layer_change(false, 900);
    CHECK(test_sent_evt_count == 1 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_LAYER_MODE_CHANGED) != 0 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED) == 0,
          "EVT carries ENABLE (LAYER_SUPPRESSED=0)");

    mock_advance_time(1500);
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_ble(0)), "BLE#0 helper_known cleared");
    CHECK(!chordis_host_sync_is_layer_suppressed(), "user ENABLE preserved (not snapped back to true)");
    CHECK(chordis_engine_get_active_layer() == 2, "layer 2 stayed active");

    chordis_host_sync_register_send_evt_cb(NULL);
    TEST_END();
}

static void test_host_sync_v3_probe_endpoint_switch_resync_and_timeout(void) {
    TEST_BEGIN("host-sync v3: endpoint switch probes target bridge and resets to default on timeout");
    const struct chordis_input_source sources[] = {
        { .source_id = 0, .layer = 0, .keycode = LANG2 },
        { .source_id = 1, .layer = 1, .keycode = LANG1 },
    };
    chordis_sources_set(sources, 2);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    test_sent_evt_count = 0;
    chordis_host_sync_register_send_evt_cb(test_evt_recorder);

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    /* Background BLE#0 reported source=1, suppress=false */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 10, rsp);
    /* Background BLE#1 reported source=1, suppress=true */
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(1), 20, rsp);

    /* Switch to BLE#0 -> immediately restores layer 1 + sends EVT(SYNC_REQ) to BLE#0 */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 100);
    CHECK(chordis_engine_get_active_layer() == 1, "BLE#0 restored layer 1 in 0ms");
    CHECK(test_sent_evt_count == 1 && test_sent_evt_last_target.ble &&
          test_sent_evt_last_target.profile == 0 &&
          (test_sent_evt_last_report[5] & CHORDIS_SYNC_FLAG_SYNC_REQ) != 0,
          "EVT(SYNC_REQ) targeted BLE#0");

    /* BLE#0 bridge replies with updated suppress=true -> overrides remembered state cleanly */
    mock_advance_time(200);
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_ble(0), 200, rsp);
    CHECK(chordis_host_sync_is_layer_suppressed() && chordis_engine_get_active_layer() == -1,
          "BLE#0 updated to suppress=true from probe reply");
    mock_advance_time(900);
    CHECK(chordis_host_sync_is_helper_known(chordis_sync_ep_ble(0)), "BLE#0 probe was cancelled");

    /* Switch to BLE#1 whose bridge died -> 0ms applies suppress=true + sends EVT(SYNC_REQ) */
    test_sent_evt_count = 0;
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(1), 1000);
    CHECK(chordis_host_sync_is_layer_suppressed(), "BLE#1 starts with remembered suppress=true");
    CHECK(test_sent_evt_count == 1 && test_sent_evt_last_target.ble &&
          test_sent_evt_last_target.profile == 1,
          "EVT(SYNC_REQ) targeted BLE#1");

    /* 500ms timeout -> BLE#1 resets to standalone default (source 0, suppress=false) */
    mock_advance_time(1600);
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_ble(1)), "BLE#1 helper_known cleared");
    CHECK(!chordis_host_sync_is_layer_suppressed(), "BLE#1 reset to DTS default (false)");
    CHECK(chordis_host_sync_get_source_id() == 0, "BLE#1 reset to source 0");

    chordis_host_sync_register_send_evt_cb(NULL);
    TEST_END();
}

/* ── Regression tests for B-1..B-7 ────────────────────────── */

static void test_prefix_thumb_char_wait_suppresses_hold_tap(void) {
    static const struct chordis_hold_config hold_lshft_100 = {
        .binding = { .behavior_dev = "hold_dummy",
                     .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
        .tapping_term_ms = 100,
    };
    TEST_BEGIN("B-1: prefix thumb + HT combo candidate never promotes to stuck HOLD");
    press_thumb(CHORDIS_SIDE_LEFT, 40, 0);
    /* KANA_HI is a combo candidate; shift0 face is KANA_BI. */
    uint32_t kana[CHORDIS_KANA_SLOTS] = {
        KANA_HI, KANA_BI, KANA_NONE, KANA_NONE, KANA_NONE
    };
    press_kana_ht(kana, 10, 20, &hold_lshft_100);

    /* Past tapping-term (120ms) but before combo-timeout (320ms): must NOT
     * promote to TRK_HOLD. */
    mock_advance_time(200);
    CHECK(!chordis_is_hold_active(), "prefix thumb char must not activate hold");
    CHECK(mock_event_count == 0, "no output before combo timeout");

    /* Combo timeout fires at 320ms -> emits shifted face, no stuck modifier. */
    mock_advance_time(320);
    CHECK(!chordis_is_hold_active(), "still no hold after combo timeout");
    expect_romaji("bi");

    release_char(10, 350);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 360);
    CHECK(!chordis_is_hold_active(), "clean state after release");
    TEST_END();
}

static void test_two_ht_combo_pending_one_promotes_to_hold(void) {
    static const struct chordis_hold_config hold_lshft_100 = {
        .binding = { .behavior_dev = "hold_dummy",
                     .param1 = HOLD_BINDING_PARAM, .param2 = 0 },
        .tapping_term_ms = 100,
    };
    static const struct chordis_hold_config hold_lctl_250 = {
        .binding = { .behavior_dev = "hold_dummy_2",
                     .param1 = HOLD_BINDING_PARAM_2, .param2 = 0 },
        .tapping_term_ms = 250,
    };
    TEST_BEGIN("B-4: two-HT combo_pending clears cleanly when one promotes to HOLD");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_100);
    press_char_ht(KANA_YU, 11, 20, &hold_lctl_250);

    /* At t=100, HI promotes to HOLD while YU remains undecided HT. */
    mock_advance_time(100);
    CHECK(chordis_is_hold_active(), "HI must be TRK_HOLD");
    CHECK(mock_event_count == 1 &&
              mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[0].value == HOLD_BINDING_PARAM,
          "only HI hold press expected");

    /* Releasing YU at t=150 must resolve YU as tap WITHOUT triggering an
     * error recovery flush that forcefully releases HI's active hold. */
    release_char(11, 150);
    CHECK(chordis_is_hold_active(), "HI hold must remain active after YU release");
    for (int i = 0; i < mock_event_count; i++) {
        CHECK(mock_event_log[i].kind != MOCK_EVT_BINDING_RELEASE,
              "HI hold binding must not be prematurely released");
    }

    release_char(10, 200);
    CHECK(!chordis_is_hold_active(), "HI hold released cleanly on physical OFF");
    TEST_END();
}

static void test_plain_combo_pair_not_hijacked_by_sidecar_ht(void) {
    TEST_BEGIN("B-4: plain+plain combo_pending is not hijacked by unrelated sidecar HT");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);  /* unrelated sidecar HT */
    press_char(KANA_HI, 11, 10);
    press_char(KANA_YU, 12, 20);                     /* combo_pending = (HI, YU) */

    /* Release HI: plain+plain combo resolves immediately without waiting on KA[HT]. */
    release_char(11, 40);
    expect_romaji("hyu");
    CHECK(!chordis_is_hold_active(), "sidecar HT must stay undecided");

    release_char(12, 50);
    release_char(10, 60);
    mock_advance_time(110);
    expect_romaji("hyuka");
    TEST_END();
}

static void test_postfix_thumb_combo_split_commits_earlier_ht_standalone(void) {
    TEST_BEGIN("B-4: postfix thumb combo split commits earlier HT standalone (spec 5.3)");
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    /* YU pressed at t=80 forms combo_pending with HI; thumb at t=120 puts
     * HI outside timeout_ms (120-0=120 >= 100) and YU inside (120-80=40 < 100). */
    press_char_with_shift(KANA_YU, KANA_YO, 11, 80);

    press_thumb(CHORDIS_SIDE_LEFT, 40, 120);
    /* HI must be committed standalone immediately and stripped of hold. */
    expect_romaji("hi");

    /* Wait past HI's original tapping_term (200ms) and thumb timeout (220ms). */
    mock_advance_time(250);
    CHECK(!chordis_is_hold_active(), "split earlier HT must not later promote to HOLD");
    expect_romaji("hiyo");

    release_char(10, 260);
    release_char(11, 270);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 280);
    TEST_END();
}

static void test_tapping_term_with_held_thumb_returns_to_thumb_held(void) {
    TEST_BEGIN("B-4: HT promotion with held thumb transitions cleanly to THUMB_HELD");
    press_char_ht(KANA_KA, 10, 0, &hold_lshft_200);
    /* Thumb arrives outside timeout_ms? No: press thumb while CHAR_WAIT, then
     * enter CHAR_THUMB_WAIT? Instead press KA[HT] (t=0), then SI (t=50, no combo),
     * then thumb (t=80 -> captures SI), release SI sequentially (t=85 -> THUMB_HELD
     * while KA[HT] remains tracked). Wait for KA tapping_term at t=200. */
    press_char(KANA_SI, 11, 50);
    press_thumb(CHORDIS_SIDE_LEFT, 40, 80);
    release_char(11, 85); /* sequential: SI emitted unshifted, state=THUMB_HELD */
    expect_romaji("si");

    mock_advance_time(200);
    CHECK(chordis_is_hold_active(), "KA sidecar promotes to HOLD while thumb is held");

    release_char(10, 250);
    CHECK(!chordis_is_hold_active(), "KA hold released");
    /* Thumb was unused after sequential release; releasing it should tap Space. */
    release_thumb(CHORDIS_SIDE_LEFT, 40, 260);
    bool got_thumb_tap = false;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_PRESS &&
            mock_event_log[i].value == dummy_thumb_tap.param1) {
            got_thumb_tap = true;
        }
    }
    CHECK(got_thumb_tap, "held thumb remained valid across HT promotion");
    TEST_END();
}

static void test_rapid_same_position_repress_no_duplicate_tracker(void) {
    TEST_BEGIN("B-5: rapid re-press of same position commits older tracker first");
    press_char(KANA_SI, 11, 20);
    release_char(11, 30); /* non-combo remains in CHAR_WAIT for Postfix window */
    CHECK(mock_event_count == 0, "SI waiting in Postfix window");

    /* Rapidly re-press pos 11 before timeout_ms: older SI must commit first
     * so no duplicate pos 11 trackers coexist. */
    press_char(KANA_SI, 11, 40);
    expect_romaji("si");

    release_char(11, 50);
    mock_advance_time(150);
    expect_romaji("sisi");
    TEST_END();
}

static void test_combo_timeout_shorter_than_timeout_ms_commits_standalone(void) {
    TEST_BEGIN("B-6: combo-timeout-ms < timeout-ms commits plain candidate at combo timeout (spec 5.2.2)");
    chordis_engine_set_combo_timeout_for_test(50);

    press_char_with_shift(KANA_HI, KANA_BI, 10, 0);

    /* At t=50 (combo-timeout-ms), plain combo candidate must commit standalone
     * immediately even though timeout-ms is 100ms. */
    mock_advance_time(50);
    expect_romaji("hi");

    /* Thumb arriving at t=70 (< timeout-ms=100) must NOT retroactively shift HI. */
    press_thumb(CHORDIS_SIDE_LEFT, 40, 70);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 90);
    release_char(10, 120);
    expect_romaji_at(0, "hi");
    bool got_thumb_tap = false;
    for (int i = 0; i < mock_event_count; i++) {
        if (mock_event_log[i].kind == MOCK_EVT_BINDING_PRESS &&
            mock_event_log[i].value == dummy_thumb_tap.param1) {
            got_thumb_tap = true;
        }
    }
    CHECK(got_thumb_tap, "thumb after combo-timeout commit should act as fresh thumb tap");

    /* HT combo candidate with combo-timeout-ms < timeout-ms ends only combo
     * eligibility at t=50 and still promotes to HOLD at t=200. */
    mock_reset();
    press_char_ht(KANA_HI, 10, 0, &hold_lshft_200);
    mock_advance_time(50);
    CHECK(mock_event_count == 0 && !chordis_is_hold_active(),
          "HT combo candidate stays alive past combo-timeout-ms");
    mock_advance_time(200);
    CHECK(chordis_is_hold_active(), "HT combo candidate still promotes at tapping_term");
    release_char(10, 250);
    TEST_END();
}

static void test_host_sync_rejects_oversized_packet(void) {
    TEST_BEGIN("B-7: host-sync rejects oversized (>20 byte) packet with ERR_BAD_HEADER");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    uint8_t oversized[CHORDIS_HOST_SYNC_REPORT_SIZE + 1] = {
        CHORDIS_HOST_SYNC_MAGIC_0, CHORDIS_HOST_SYNC_MAGIC_1,
        CHORDIS_HOST_SYNC_VERSION, CHORDIS_SYNC_CMD_SOURCE,
        1
    };
    oversized[CHORDIS_HOST_SYNC_REPORT_SIZE] = 0xAA;
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    chordis_host_sync_handle_packet(oversized, sizeof(oversized),
                                    chordis_sync_ep_usb(), 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR &&
              rsp[5] == CHORDIS_SYNC_ERR_BAD_HEADER,
          "oversized packet must return ERR_BAD_HEADER");
    CHECK(chordis_engine_get_active_layer() == -1,
          "oversized packet must not activate layer");
    TEST_END();
}

static void test_host_sync_auto_off_deactivates_layer_activated_before_release(void) {
    TEST_BEGIN("B-7: default-layer AUTO_OFF still closes layer activated before mod release");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());

    /* Start in suppressed normal-layout mode (layer=-1, source_id=1). */
    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_source_req(req, 1, CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 10, rsp);
    CHECK(chordis_engine_get_active_layer() == -1, "layer initially suppressed");

    /* Arm default-layer AUTO_OFF (layer 0) while Ctrl is held. */
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_arm_auto_off_for_test(0, 20);

    /* Before Ctrl is released, host clears suppress_layer -> layer 1 opens.
     * Per spec, AUTO_OFF is not cancelled. */
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 30, rsp);
    CHECK(chordis_engine_get_active_layer() == 1, "layer 1 opened while AUTO_OFF armed");

    /* Release Ctrl and complete AUTO_OFF: layer 1 MUST be deactivated + LANG2 sent. */
    mock_explicit_mods = 0;
    int completed = chordis_engine_complete_pending_off_if_ready(40);
    CHECK(completed == 0, "layer 1 must deactivate synchronously to default layer");
    CHECK(chordis_engine_get_active_layer() == -1, "active layer must be -1");
    CHECK(!chordis_host_sync_is_ime_on(), "ime_on cleared after AUTO_OFF");
    expect_raw_keycode(LANG2, "LANG2");
    TEST_END();
}

static void test_potential_chain_index_both_directions(void) {
    TEST_BEGIN("P-1: indexed potential-chain holds both (yu+daku) and (daku+yu) for 3rd key");
    uint32_t he_yu[CHORDIS_KANA_SLOTS] = {
        KANA_HE, KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t daku[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_MA, KANA_NONE, KANA_DAKUTEN, KANA_NONE
    };
    uint32_t hi[CHORDIS_KANA_SLOTS] = {
        KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE
    };

    /* Forward order: he_yu + daku (potential chain) + hi -> byu */
    press_kana(he_yu, 10, 0);
    press_kana(daku, 11, 10);
    CHECK(mock_event_count == 0, "yu+daku must stay pending for potential chain");
    press_kana(hi, 12, 20);
    expect_romaji("byu");
    release_char(10, 40);
    release_char(11, 45);
    release_char(12, 50);

    /* Reverse order: daku + he_yu (potential chain) + hi -> byu */
    mock_reset();
    press_kana(daku, 11, 100);
    press_kana(he_yu, 10, 110);
    CHECK(mock_event_count == 0, "daku+yu must stay pending for potential chain");
    press_kana(hi, 12, 120);
    expect_romaji("byu");
    release_char(11, 140);
    release_char(10, 145);
    release_char(12, 150);
    TEST_END();
}

static void test_release_retry_supports_duplicate_position_slots(void) {
    TEST_BEGIN("P-2: release retry table retains multiple failures at same position");
    struct zmk_behavior_binding b1 = { .behavior_dev = "b1", .param1 = 0x111 };
    struct zmk_behavior_binding b2 = { .behavior_dev = "b2", .param1 = 0x222 };
    struct zmk_behavior_binding_event ev1 = { .position = 7, .timestamp = 10 };
    struct zmk_behavior_binding_event ev2 = { .position = 7, .timestamp = 12 };

    mock_binding_release_error = -EAGAIN;
    int r1 = chordis_binding_release_or_defer(&b1, ev1);
    int r2 = chordis_binding_release_or_defer(&b2, ev2);
    CHECK(r1 == -EAGAIN && r2 == -EAGAIN,
          "both failures at same position should be deferred (got %d, %d)", r1, r2);
    CHECK(chordis_binding_release_pending(), "retry should be pending");

    mock_binding_release_error = 0;
    mock_advance_time(25);
    CHECK(!chordis_binding_release_pending(), "all deferred releases should complete");
    CHECK(mock_event_count == 2 &&
              mock_event_log[0].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[0].value == 0x111 &&
              mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[1].value == 0x222,
          "both deferred bindings at pos 7 must be released");
    TEST_END();
}

static void test_auto_off_custom_and_disabled_ime_keycode(void) {
    TEST_BEGIN("S-5: auto-off-ime-keycode supports custom keycode and 0 (disabled)");
    const uint32_t custom_ime_key = ZMK_HID_USAGE(HID_USAGE_KEY, 0x8B); /* INT5 */

    chordis_set_active_layer(1);
    chordis_engine_set_auto_off_ime_keycode_for_test(custom_ime_key);
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_arm_auto_off_for_test(1, 10);
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(20) == 0,
          "layer 1 should deactivate on auto-off");
    expect_raw_keycode(custom_ime_key, "custom auto-off IME key");

    /* Setting 0 suppresses IME keycode emission while still deactivating layer. */
    mock_reset();
    chordis_set_active_layer(1);
    chordis_engine_set_auto_off_ime_keycode_for_test(0);
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_arm_auto_off_for_test(1, 30);
    mock_explicit_mods = 0;
    CHECK(chordis_engine_complete_pending_off_if_ready(40) == 0,
          "layer 1 should deactivate when auto-off-ime-keycode is 0");
    CHECK(mock_event_count == 0, "no IME keycode should be emitted when set to 0");
    TEST_END();
}

static void test_release_retry_abandons_after_max_attempts(void) {
    TEST_BEGIN("S-3: binding release retry abandons after 100 attempts and unblocks input");
    struct zmk_behavior_binding stuck = { .behavior_dev = "stuck", .param1 = 0x999 };
    struct zmk_behavior_binding_event ev = { .position = 7, .timestamp = 0 };

    mock_binding_release_error = -EIO;
    int ret = chordis_binding_release_or_defer(&stuck, ev);
    CHECK(ret == -EIO, "initial release failure returns error");
    CHECK(chordis_binding_release_pending(), "retry pending initially");

    /* Advance 990ms (99 attempts): still pending. */
    mock_advance_time(990);
    CHECK(chordis_binding_release_pending(), "still retrying before 100th attempt");

    /* 100th attempt at 1000ms abandons slot and unblocks the engine. */
    mock_advance_time(1000);
    CHECK(!chordis_binding_release_pending(), "retry abandoned after 100 attempts");

    mock_binding_release_error = 0;
    press_char(KANA_KA, 10, 1020);
    release_char(10, 1040);
    mock_advance_time(1130);
    expect_romaji("ka");
    TEST_END();
}

static void test_hold_release_retry_abandons_after_max_attempts(void) {
    TEST_BEGIN("S-3: hold release retry abandons after 100 attempts and completes pending OFF");
    sync_init_default_sources();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE], rsp[CHORDIS_HOST_SYNC_REPORT_SIZE];
    sync_make_source_req(req, 1, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(chordis_engine_get_active_layer() == 1, "layer active");

    press_char_ht(KANA_KA, 10, 10, &hold_lshft_200);
    mock_advance_time(210);
    CHECK(chordis_is_hold_active(), "hold active");

    /* Host sends SOURCE 0 while hold is active -> deferred HOST_SYNC OFF. */
    sync_make_source_req(req, 0, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 220, rsp);
    CHECK(chordis_engine_is_pending_off(), "HOST_SYNC OFF deferred during hold");

    /* Permanent failure on hold release. */
    mock_binding_release_error = -EIO;
    release_char(10, 230);
    CHECK(chordis_is_hold_active(), "hold stays active while retrying");

    mock_advance_time(1220); /* 99 retries (240..1220) */
    CHECK(chordis_is_hold_active(), "still retrying before 100th attempt");

    mock_advance_time(1230); /* 100th retry abandons hold & schedules pending OFF */
    CHECK(!chordis_is_hold_active(), "hold abandoned after 100 attempts");
    CHECK(chordis_engine_get_active_layer() == -1,
          "deferred HOST_SYNC OFF completes after hold abandonment");
    TEST_END();
}

static void test_char_thumb_wait_d1_gt_d2_buffers_combo_candidate(void) {
    TEST_BEGIN("S-7: CHAR_THUMB_WAIT d1>d2 buffers combo candidate into THUMB_CHAR_WAIT");
    /* KA (t=0) -> thumb (t=60, d1=60) -> HI (t=70, d2=10 < d1).
     * KA emits unshifted; HI is a combo candidate so it enters THUMB_CHAR_WAIT.
     * Pressing YU (t=80) resolves shifted combo HI+YU -> HYU. */
    press_char(KANA_KA, 10, 0);
    press_thumb(CHORDIS_SIDE_LEFT, 40, 60);
    press_char_with_shift(KANA_HI, KANA_BI, 11, 70);
    expect_romaji("ka"); /* HI is buffered in THUMB_CHAR_WAIT, not emitted yet */

    press_char(KANA_YU, 12, 80);
    expect_romaji("kahyu");

    release_char(10, 100);
    release_char(11, 105);
    release_char(12, 110);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 120);
    TEST_END();
}

static void test_extended_kana_portable_romaji_and_silent_markers(void) {
    TEST_BEGIN("S-6: extended kana use portable romaji and standalone markers are silent");
    chordis_output_kana(KANA_WI, 10);
    chordis_output_kana(KANA_WE, 20);
    chordis_output_kana(KANA_WO2, 30);
    chordis_output_kana(KANA_TU2, 40);
    chordis_output_kana(KANA_DU2, 50);
    chordis_output_kana(KANA_DAKUTEN, 60);
    chordis_output_kana(KANA_DAKUTEN_L, 61);
    chordis_output_kana(KANA_DAKUTEN_R, 62);
    chordis_output_kana(KANA_HANDAKUTEN, 70);
    chordis_output_kana(KANA_HANDAKUTEN_L, 71);
    chordis_output_kana(KANA_HANDAKUTEN_R, 72);
    chordis_output_kana(KANA_KOGAKI, 80);
    expect_romaji("uxiuxeuxotoxudoxu");

    mock_reset();
    chordis_output_kana(KANA_VA, 90);
    chordis_output_kana(KANA_VI, 91);
    chordis_output_kana(KANA_VE, 92);
    chordis_output_kana(KANA_VO, 93);
    chordis_output_kana(KANA_VYU, 94);
    chordis_output_kana(KANA_TYU2, 95);
    chordis_output_kana(KANA_DYU2, 96);
    chordis_output_kana(KANA_FYU, 97);
    expect_romaji("vavivevovuxyuthudhuhuxyu");
    TEST_END();
}

static void test_cross_hand_dakuten_markers(void) {
    TEST_BEGIN("S-2.1: cross-hand dakuten markers prevent same-hand misfire");
    chordis_register_char_combo(KANA_DAKUTEN_L, KANA_TA, KANA_DA);
    chordis_register_char_combo(KANA_DAKUTEN_R, KANA_TO, KANA_DO);

    uint32_t key_f[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_MA, KANA_NONE, KANA_DAKUTEN_L, KANA_NONE
    };
    uint32_t key_j[CHORDIS_KANA_SLOTS] = {
        KANA_A, KANA_NO, KANA_NONE, KANA_DAKUTEN_R, KANA_NONE
    };

    /* Same-hand F(left) + D(left: TO) must NOT fire DO — emits "ka" + "to". */
    press_kana(key_f, 10, 0);
    press_char(KANA_TO, 11, 20);
    release_char(10, 40);
    release_char(11, 50);
    expect_romaji("kato");

    /* Cross-hand F(left) + N(right: TA) fires DA. */
    mock_reset();
    press_kana(key_f, 10, 100);
    press_char(KANA_TA, 12, 120);
    release_char(12, 150);
    release_char(10, 170);
    expect_romaji("da");

    /* Cross-hand J(right) + D(left: TO) fires DO. */
    mock_reset();
    press_kana(key_j, 13, 200);
    press_char(KANA_TO, 11, 220);
    release_char(11, 250);
    release_char(13, 270);
    expect_romaji("do");

    /* Same-hand J(right) + N(right: TA) must NOT fire DA — emits "a" + "ta". */
    mock_reset();
    press_kana(key_j, 13, 300);
    press_char(KANA_TA, 12, 320);
    release_char(13, 340);
    release_char(12, 350);
    expect_romaji("ata");
    TEST_END();
}

static void test_shifted_combo_prefers_both_shifted_faces(void) {
    TEST_BEGIN("S-2.2: shifted combo prioritizes both current shift faces symmetrically");
    /* HI+YU -> HYU is already registered; also register HI+YO -> HYO.
     * Key A = [KANA_YU, KANA_HI], Key B = [KANA_YU, KANA_YO].
     * Under SHIFT_0:
     *   - both shifted = HI + YO -> HYO (Priority 1, order-independent!)
     *   - shifted_A + unshifted_B = HI + YU -> HYU (old Priority 1 would beat HYO) */
    chordis_register_char_combo(KANA_HI, KANA_YO, KANA_HYO);

    uint32_t key_a[CHORDIS_KANA_SLOTS] = {
        KANA_YU, KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t key_b[CHORDIS_KANA_SLOTS] = {
        KANA_YU, KANA_YO, KANA_NONE, KANA_NONE, KANA_NONE
    };

    /* Order A -> B under SHIFT_0 -> HYO */
    press_thumb(CHORDIS_SIDE_LEFT, 40, 0);
    press_kana(key_a, 10, 10);
    press_kana(key_b, 11, 20);
    release_char(11, 40);
    release_char(10, 50);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 60);
    expect_romaji("hyo");

    /* Reverse order B -> A under SHIFT_0 -> also HYO */
    mock_reset();
    press_thumb(CHORDIS_SIDE_LEFT, 40, 100);
    press_kana(key_b, 11, 110);
    press_kana(key_a, 10, 120);
    release_char(10, 140);
    release_char(11, 150);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 160);
    expect_romaji("hyo");
    TEST_END();
}

static void test_combo_match_modes(void) {
    TEST_BEGIN("S-2.3: combo match-mode controls face and shift participation");
    /* Use fresh kana pairs not present in register_test_combos() */
    chordis_register_char_combo_with_mode(KANA_TE, KANA_RU, KANA_RYO,
                                          CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo_with_mode(KANA_KE, KANA_MI, KANA_MYA,
                                          CHORDIS_COMBO_MATCH_ACTIVE_FACE_ONLY);
    chordis_register_char_combo_with_mode(KANA_RO, KANA_SE, KANA_SYE,
                                          CHORDIS_COMBO_MATCH_SHIFTED_ONLY);

    /* 1. UNSHIFTED_ONLY: matches kana[0]+kana[0] when unshifted */
    uint32_t k_te_unshifted[CHORDIS_KANA_SLOTS] = { KANA_TE, KANA_RI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ru_unshifted[CHORDIS_KANA_SLOTS] = { KANA_RU, KANA_YO, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k_te_unshifted, 10, 0);
    press_kana(k_ru_unshifted, 11, 10);
    release_char(11, 30);
    release_char(10, 40);
    expect_romaji("ryo");

    /* UNSHIFTED_ONLY must NOT match shift faces when unshifted, nor when shifted */
    mock_reset();
    uint32_t k_te_on_shift[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_TE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ru_on_shift[CHORDIS_KANA_SLOTS] = { KANA_NU, KANA_RU, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k_te_on_shift, 10, 100);
    press_kana(k_ru_on_shift, 11, 110);
    release_char(11, 130);
    release_char(10, 140);
    mock_advance_time(250);
    expect_romaji("nanu");

    mock_reset();
    press_thumb(CHORDIS_SIDE_LEFT, 40, 300);
    press_kana(k_te_on_shift, 10, 310);
    press_kana(k_ru_on_shift, 11, 320);
    release_char(11, 330);
    release_char(10, 340);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 350);
    expect_romaji("teru");

    /* 2. ACTIVE_FACE_ONLY: matches shifted+shifted, NOT unshifted+shift-face */
    mock_reset();
    uint32_t k_ke_s[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_KE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_mi_s[CHORDIS_KANA_SLOTS] = { KANA_NU, KANA_MI, KANA_NONE, KANA_NONE, KANA_NONE };
    /* Unshifted: shift faces must not trigger ACTIVE_FACE_ONLY */
    press_kana(k_ke_s, 10, 400);
    press_kana(k_mi_s, 11, 410);
    release_char(11, 420);
    release_char(10, 430);
    mock_advance_time(550);
    expect_romaji("nanu");
    /* Shifted: both on SHIFT_0 triggers ACTIVE_FACE_ONLY -> MYA */
    mock_reset();
    press_thumb(CHORDIS_SIDE_LEFT, 40, 600);
    press_kana(k_ke_s, 10, 610);
    press_kana(k_mi_s, 11, 620);
    release_char(11, 640);
    release_char(10, 650);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 660);
    expect_romaji("mya");

    /* 3. SHIFTED_ONLY: never triggers unshifted (and emits on normal timeout,
     * not release-driven), triggers when shifted. */
    mock_reset();
    uint32_t k_ro[CHORDIS_KANA_SLOTS] = { KANA_RO, KANA_RO, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_se[CHORDIS_KANA_SLOTS] = { KANA_SE, KANA_SE, KANA_NONE, KANA_NONE, KANA_NONE };
    press_kana(k_ro, 10, 700);
    release_char(10, 710);
    CHECK(mock_event_count == 0, "SHIFTED_ONLY key is not an unshifted combo candidate");
    mock_advance_time(810);
    expect_romaji("ro");

    mock_reset();
    press_thumb(CHORDIS_SIDE_LEFT, 40, 900);
    press_kana(k_ro, 10, 910);
    press_kana(k_se, 11, 920);
    release_char(11, 940);
    release_char(10, 950);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 960);
    expect_romaji("sye");
    TEST_END();
}

static void test_combo_crossing_rollover_and_max_gap(void) {
    TEST_BEGIN("S-2.4: crossing-release rollover detection and combo-max-gap-ms");

    /* 1. Crossing release with short overlap (gap=60, overlap=10 < 20):
     *    HI commits standalone ("hi"), YU remains in CHAR_WAIT and commits on release ("yu"). */
    press_char(KANA_HI, 10, 0);
    press_char(KANA_YU, 11, 60);
    release_char(10, 70);
    expect_romaji("hi");
    release_char(11, 110);
    expect_romaji("hiyu");

    /* 2. Crossing release with overlap >= min(20) but gap > overlap * 1 (gap=40, overlap=25):
     *    Default ratio=1 (Naginata-style) treats this as rollover ("hi" then "yu"). */
    mock_reset();
    press_char(KANA_HI, 10, 200);
    press_char(KANA_YU, 11, 240);
    release_char(10, 265);
    expect_romaji("hi");
    release_char(11, 300);
    expect_romaji("hiyu");

    /* 3. Same timing with ratio=2 (40 <= 25*2): resolves as simultaneous combo ("hyu"). */
    mock_reset();
    chordis_engine_set_combo_rollover_for_test(0, 2, 20);
    press_char(KANA_HI, 10, 400);
    press_char(KANA_YU, 11, 440);
    release_char(10, 465);
    expect_romaji("hyu");
    release_char(11, 500);

    /* 4. Nested release (key2 released before key1) ALWAYS resolves as combo even
     *    when press gap is large (150ms) and combo-max-gap-ms == 0. */
    mock_reset();
    chordis_engine_set_combo_rollover_for_test(0, 1, 20);
    press_char(KANA_HI, 10, 600);
    press_char(KANA_YU, 11, 750);
    release_char(11, 760);
    expect_romaji("hyu");
    release_char(10, 800);

    /* 5. combo-max-gap-ms = 50 rejects a 60ms press gap even on nested release. */
    mock_reset();
    chordis_engine_set_combo_rollover_for_test(50, 1, 20);
    press_char(KANA_HI, 10, 900);
    press_char(KANA_YU, 11, 960);
    release_char(11, 980);
    release_char(10, 1000);
    expect_romaji("hiyu");

    /* 6. combo-max-gap-ms = 50 still allows a 40ms gap on nested release. */
    mock_reset();
    press_char(KANA_HI, 10, 1100);
    press_char(KANA_YU, 11, 1140);
    release_char(11, 1160);
    expect_romaji("hyu");
    release_char(10, 1180);

    /* 7. After crossing rollover frees t1, t2 can still pair with a 3rd key or thumb! */
    mock_reset();
    chordis_engine_set_combo_rollover_for_test(0, 1, 20);
    press_char(KANA_HI, 10, 1300);
    press_char(KANA_YU, 11, 1360);
    release_char(10, 1370); /* HI commits standalone, YU stays in CHAR_WAIT */
    expect_romaji("hi");
    press_char(KANA_HI, 12, 1380); /* YU + new HI -> HYU */
    release_char(12, 1410);
    expect_romaji("hihyu");
    release_char(11, 1430);
    TEST_END();
}

static void test_chain_failure_fallback_and_d1_d2_partition(void) {
    TEST_BEGIN("S-2.5: 3-key chain failure rescues (t2, t3) and applies d1/d2 partition");
    chordis_register_char_combo(KANA_DAKUTEN, KANA_KO, KANA_GO);
    chordis_register_char_combo(KANA_YU, KANA_RI, KANA_RYU);

    uint32_t he_yu[CHORDIS_KANA_SLOTS] = {
        KANA_HE, KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE
    };
    uint32_t daku[CHORDIS_KANA_SLOTS] = {
        KANA_KA, KANA_MA, KANA_NONE, KANA_DAKUTEN, KANA_NONE
    };

    /* Case A: (he_yu, daku) buffered only for potential chain (HI+YU+DAKUTEN=BYU).
     * 3rd key KO fails 3-key chain, commits t1 ("he"), and rescues daku+KO -> "go"! */
    press_kana(he_yu, 10, 0);
    press_kana(daku, 11, 20);
    press_char(KANA_KO, 12, 40);
    release_char(12, 60);
    release_char(11, 70);
    release_char(10, 80);
    expect_romaji("hego");

    /* Case A with HT t2 and no (t2, t3) combo: t1 commits ("he"), t2 HT stays alive
     * instead of being prematurely flushed! */
    mock_reset();
    press_kana(he_yu, 10, 100);
    press_kana_ht(daku, 11, 120, &hold_lshft_200);
    press_char(KANA_NO, 12, 140);
    expect_romaji("he");
    release_char(12, 150);
    release_char(10, 160);
    mock_advance_time(320); /* daku HT promotes to HOLD after tapping_term (120+200) */
    CHECK(chordis_is_hold_active(), "t2 HT must remain alive after potential-chain fallback");
    release_char(11, 350);

    /* Case C (d1 <= d2): HI(0) -> YU(10) -> RI(40) (d1=10 <= d2=30) -> HYU + RI */
    mock_reset();
    press_char(KANA_HI, 10, 500);
    press_char(KANA_YU, 11, 510);
    press_char(KANA_RI, 12, 540);
    expect_romaji("hyu");
    release_char(12, 560);
    release_char(11, 570);
    release_char(10, 580);
    expect_romaji("hyuri");

    /* Case C (d1 == d2): tie prefers earlier pair (HI+YU -> HYU, then RI) */
    mock_reset();
    press_char(KANA_HI, 10, 700);
    press_char(KANA_YU, 11, 720);
    press_char(KANA_RI, 12, 740);
    expect_romaji("hyu");
    release_char(12, 760);
    release_char(11, 770);
    release_char(10, 780);
    expect_romaji("hyuri");

    /* Case C (d1 > d2): HI(0) -> YU(40) -> RI(50) (d1=40 > d2=10) -> HI + RYU */
    mock_reset();
    press_char(KANA_HI, 10, 900);
    press_char(KANA_YU, 11, 940);
    press_char(KANA_RI, 12, 950);
    expect_romaji("hi");
    release_char(12, 970);
    release_char(11, 980);
    release_char(10, 990);
    expect_romaji("hiryu");

    /* Potential-chain t1 release preserves still-held t2 even when overlap >= gap:
     * he_yu(0) -> daku(30) -> he_yu OFF(65, overlap=35 >= gap=30) -> KO(75) -> "hego". */
    mock_reset();
    press_kana(he_yu, 10, 1100);
    press_kana(daku, 11, 1130);
    release_char(10, 1165);
    expect_romaji("he");
    press_char(KANA_KO, 12, 1175);
    release_char(12, 1195);
    release_char(11, 1210);
    expect_romaji("hego");

    /* Chained 2-key rollover across consecutive combo pairs (HI+YU and YU+RI):
     * HI(0) -> YU(60) -> HI OFF(70) -> RI(130) -> YU OFF(140) -> RI OFF(190) -> "hiyuri". */
    mock_reset();
    press_char(KANA_HI, 10, 1300);
    press_char(KANA_YU, 11, 1360);
    release_char(10, 1370);
    expect_romaji("hi");
    press_char(KANA_RI, 12, 1430);
    release_char(11, 1440);
    expect_romaji("hiyu");
    release_char(12, 1490);
    expect_romaji("hiyuri");
    TEST_END();
}

static void test_direct_triple_combo_all_orders_and_no_2key_output(void) {
    TEST_BEGIN("direct 3-key combo: all 6 orders match, no 2-key subset output");
    /* Register direct 3-key combo: て(E) + 右半濁音(M) + い(K) → てぃ (thi).
     * Also register M + ひ(X) → ぴ (pi) so we can verify failed-triple rescue. */
    chordis_register_char_combo3(KANA_TE, KANA_HANDAKUTEN_R, KANA_I, KANA_TI2);
    chordis_register_char_combo(KANA_HANDAKUTEN_R, KANA_HI, KANA_PI);

    uint32_t key_e[CHORDIS_KANA_SLOTS] = { KANA_TE, KANA_RI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_m[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_KUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_R };
    uint32_t key_k[CHORDIS_KANA_SLOTS] = { KANA_I, KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_x[CHORDIS_KANA_SLOTS] = { KANA_HI, KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE };

    const uint32_t *keys[3] = { key_e, key_m, key_k };
    const uint32_t pos[3]   = { 10, 11, 12 };
    const int perms[6][3] = {
        { 0, 1, 2 }, { 0, 2, 1 },
        { 1, 0, 2 }, { 1, 2, 0 },
        { 2, 0, 1 }, { 2, 1, 0 },
    };

    /* All 6 press permutations must produce "thi" immediately on 3rd key press */
    for (int p = 0; p < 6; p++) {
        int64_t base = (int64_t)p * 500;
        mock_reset();
        press_kana(keys[perms[p][0]], pos[perms[p][0]], base + 0);
        press_kana(keys[perms[p][1]], pos[perms[p][1]], base + 15);
        CHECK(mock_event_count == 0, "2-key subset must stay pending before 3rd key");
        press_kana(keys[perms[p][2]], pos[perms[p][2]], base + 30);
        expect_romaji("thi");
        release_char(pos[perms[p][2]], base + 50);
        release_char(pos[perms[p][1]], base + 60);
        release_char(pos[perms[p][0]], base + 70);
    }

    /* 2-key subset nested release (E+K -> "tei", M+K -> "nai", E+M -> "tena") */
    mock_reset();
    press_kana(key_e, 10, 4000);
    press_kana(key_k, 12, 4015);
    release_char(12, 4035);
    release_char(10, 4050);
    expect_romaji("tei");

    mock_reset();
    press_kana(key_m, 11, 4500);
    press_kana(key_k, 12, 4515);
    release_char(12, 4535);
    release_char(11, 4550);
    expect_romaji("nai");

    /* Crossing rollover on 2-key subset commits t1 standalone and keeps t2 */
    mock_reset();
    press_kana(key_e, 10, 5000);
    press_kana(key_m, 11, 5020);
    release_char(10, 5055);
    expect_romaji("te");
    release_char(11, 5080);
    expect_romaji("tena");

    /* Failed 3rd key rescues (t2, t3): E + M (potential triple) + X(ひ) -> "te" + "pi" */
    mock_reset();
    press_kana(key_e, 10, 5500);
    press_kana(key_m, 11, 5515);
    press_kana(key_x, 13, 5530);
    release_char(13, 5550);
    release_char(11, 5560);
    release_char(10, 5570);
    expect_romaji("tepi");
    TEST_END();
}

static void test_direct_triple_combo_match_modes_and_shifted(void) {
    TEST_BEGIN("direct 3-key combo: match-mode filtering and no thumb-held delay");
    /* UNSHIFTED_ONLY direct triple: only matches kana[0] on all 3 keys */
    chordis_register_char_combo3_with_mode(
        KANA_NU, KANA_NE, KANA_MU, KANA_WE, CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    /* SHIFTED_ONLY direct triple: ignored in unshifted CHAR_WAIT */
    chordis_register_char_combo3_with_mode(
        KANA_MA, KANA_ME, KANA_MO, KANA_WO2, CHORDIS_COMBO_MATCH_SHIFTED_ONLY);

    uint32_t k_nu[CHORDIS_KANA_SLOTS] = { KANA_NU, KANA_WA, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ne[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_WO, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_mu[CHORDIS_KANA_SLOTS] = { KANA_MU, KANA_NN, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ne_shift_only[CHORDIS_KANA_SLOTS] = { KANA_RA, KANA_NE, KANA_NONE, KANA_NONE, KANA_NONE };

    /* Matching on kana[0] works */
    press_kana(k_nu, 10, 0);
    press_kana(k_ne, 11, 15);
    press_kana(k_mu, 12, 30);
    expect_romaji("uxe");
    release_char(12, 50);
    release_char(11, 60);
    release_char(10, 70);

    /* Non-face-0 operand does NOT match UNSHIFTED_ONLY direct triple (nor is it
     * an unshifted combo candidate, so k_ne_shift_only commits on normal timeout). */
    mock_reset();
    press_kana(k_nu, 10, 500);
    press_kana(k_ne_shift_only, 11, 515);
    expect_romaji("nu"); /* committed immediately, not held as potential triple */
    release_char(11, 540);
    release_char(10, 550);
    CHECK(mock_fire_pending_timer(), "non-combo key commits on char timeout");
    expect_romaji("nura");

    /* Direct 3-key combo must NOT delay THUMB_HELD prefix output */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 1000);
    press_kana(k_nu, 10, 1020);
    expect_romaji("wa"); /* emitted immediately without waiting in THUMB_CHAR_WAIT */
    release_char(10, 1040);
    release_thumb(CHORDIS_SHIFT_0, 30, 1060);

    /* SHIFTED_ONLY direct triple is not active in unshifted CHAR_WAIT */
    mock_reset();
    press_char(KANA_MA, 10, 1500);
    press_char(KANA_ME, 11, 1515);
    expect_romaji("ma"); /* not held as potential triple */
    release_char(11, 1540);
    release_char(10, 1550);
    CHECK(mock_fire_pending_timer(), "non-combo key commits on char timeout");
    expect_romaji("mame");
    TEST_END();
}

static void test_naginata_v18_preset_and_gairaion(void) {
    TEST_BEGIN("Naginata v18: Q kogaki, F+L+;->vu, ;+F V-row, gairaion, V+M RET, H+J binding");
    /* Register the v18 preset combos exercised here */
    chordis_register_char_combo(KANA_DAKUTEN_L, KANA_TU, KANA_DU);
    chordis_register_char_combo(KANA_DAKUTEN_L, KANA_HU, KANA_BU);
    chordis_register_char_combo(KANA_KOGAKI, KANA_U, KANA_SMALL_U);
    chordis_register_char_combo(KANA_KOGAKI, KANA_A, KANA_SMALL_A);
    chordis_register_char_combo(KANA_HANDAKUTEN_L, KANA_HU, KANA_PU);
    chordis_register_char_combo(KANA_DAKUTEN_R, KANA_TI, KANA_DI);
    chordis_register_char_combo(KANA_DI, KANA_YA, KANA_DYA);
    chordis_register_char_combo3(KANA_HU, KANA_HANDAKUTEN_L, KANA_A, KANA_FA);
    chordis_register_char_combo3(KANA_HU, KANA_HANDAKUTEN_L, KANA_YU, KANA_FYU);
    chordis_register_char_combo3(KANA_HU, KANA_DAKUTEN_L, KANA_A, KANA_VA);
    chordis_register_char_combo3(KANA_HU, KANA_DAKUTEN_L, KANA_YU, KANA_VYU);
    chordis_register_char_combo3(KANA_DAKUTEN_L, KANA_U, KANA_CHOUON, KANA_VU);
    chordis_register_char_combo3(KANA_TE, KANA_DAKUTEN_R, KANA_YU, KANA_DYU2);
    chordis_register_char_combo3(KANA_U, KANA_HANDAKUTEN_L, KANA_I, KANA_WI);
    chordis_register_char_combo3(KANA_TU, KANA_HANDAKUTEN_L, KANA_A, KANA_TSA);
    chordis_register_char_combo3(KANA_TI, KANA_DAKUTEN_R, KANA_E, KANA_DYE);
    chordis_register_char_combo3(KANA_KU, KANA_HANDAKUTEN_L, KANA_A, KANA_KWA);
    chordis_register_char_combo3(KANA_KU, KANA_HANDAKUTEN_L, KANA_WA, KANA_KWA2);
    chordis_register_char_combo3(KANA_KU, KANA_DAKUTEN_L, KANA_A, KANA_GWA);
    chordis_register_char_combo3(KANA_KU, KANA_DAKUTEN_L, KANA_WA, KANA_GWA2);
    chordis_register_char_combo_with_mode(KANA_KO, KANA_NA, CDIS_KEY(RET),
                                          CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    struct zmk_behavior_binding hj_binding = {
        .behavior_dev = "cdis_src",
        .param1 = 1,
        .param2 = 0,
    };
    chordis_register_char_combo_binding_with_mode(KANA_KU, KANA_A, &hj_binding,
                                                  CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);

    uint32_t key_q[CHORDIS_KANA_SLOTS]   = { KANA_KOGAKI, KANA_KOGAKI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_e[CHORDIS_KANA_SLOTS]   = { KANA_TE, KANA_RI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_f[CHORDIS_KANA_SLOTS]   = { KANA_KA, KANA_MA, KANA_NONE, KANA_DAKUTEN_L, KANA_NONE };
    uint32_t key_g[CHORDIS_KANA_SLOTS]   = { KANA_SMALL_TU, KANA_TI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_h[CHORDIS_KANA_SLOTS]   = { KANA_KU, KANA_YA, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_j[CHORDIS_KANA_SLOTS]   = { KANA_A, KANA_NO, KANA_NONE, KANA_DAKUTEN_R, KANA_NONE };
    uint32_t key_k[CHORDIS_KANA_SLOTS]   = { KANA_I, KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_l[CHORDIS_KANA_SLOTS]   = { KANA_U, KANA_TU, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_o[CHORDIS_KANA_SLOTS]   = { KANA_SU, KANA_E, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_p[CHORDIS_KANA_SLOTS]   = { KANA_HE, KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_sc[CHORDIS_KANA_SLOTS]  = { KANA_CHOUON, KANA_HU, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t key_v[CHORDIS_KANA_SLOTS]   = { KANA_KO, KANA_TOUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_L };
    uint32_t key_m[CHORDIS_KANA_SLOTS]   = { KANA_NA, KANA_KUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_R };
    uint32_t key_dot[CHORDIS_KANA_SLOTS] = { KANA_RA, KANA_WA, KANA_NONE, KANA_NONE, KANA_NONE };

    /* 1. F + L -> "du" (づ), F + ; -> "bu" (ぶ), F + L + ; -> "vu" (ヴ) */
    press_kana(key_f, 10, 0);
    press_kana(key_l, 11, 15);
    release_char(11, 40);
    release_char(10, 50);
    expect_romaji("du");

    mock_reset();
    press_kana(key_f, 10, 200);
    press_kana(key_sc, 11, 215);
    release_char(11, 240);
    release_char(10, 250);
    expect_romaji("bu");

    mock_reset();
    press_kana(key_f, 10, 350);
    press_kana(key_l, 11, 365);
    press_kana(key_sc, 12, 380);
    expect_romaji("vu");
    release_char(12, 400);
    release_char(11, 410);
    release_char(10, 420);

    /* 2. Q alone -> no output (v18 kogaki-only); Q + L -> "xu"; Q + J -> "xa" */
    mock_reset();
    press_kana(key_q, 10, 500);
    release_char(10, 530);
    CHECK(mock_event_count == 0, "Q alone produces no output in v18");

    mock_reset();
    press_kana(key_q, 10, 1000);
    press_kana(key_l, 11, 1015);
    release_char(11, 1040);
    release_char(10, 1050);
    expect_romaji("xu");

    mock_reset();
    press_kana(key_q, 10, 1500);
    press_kana(key_j, 11, 1515);
    release_char(11, 1540);
    release_char(10, 1550);
    expect_romaji("xa");

    /* 3. Symmetric F-row (V) & V-row (F): ;+V+J->fa, ;+V+P->huxyu, ;+F+J->va, ;+F+P->vuxyu */
    mock_reset();
    press_kana(key_v, 10, 2000);
    press_kana(key_sc, 11, 2015);
    release_char(11, 2040);
    release_char(10, 2050);
    expect_romaji("pu");

    mock_reset();
    press_kana(key_sc, 10, 2500);
    press_kana(key_v, 11, 2515);
    press_kana(key_j, 12, 2530);
    expect_romaji("fa");
    release_char(12, 2550);
    release_char(11, 2560);
    release_char(10, 2570);

    mock_reset();
    press_kana(key_sc, 10, 3000);
    press_kana(key_v, 11, 3015);
    press_kana(key_p, 12, 3030);
    expect_romaji("huxyu");
    release_char(12, 3050);
    release_char(11, 3060);
    release_char(10, 3070);

    mock_reset();
    press_kana(key_sc, 10, 3500);
    press_kana(key_f, 11, 3515);
    press_kana(key_j, 12, 3530);
    expect_romaji("va");
    release_char(12, 3550);
    release_char(11, 3560);
    release_char(10, 3570);

    mock_reset();
    press_kana(key_sc, 10, 4000);
    press_kana(key_f, 11, 4015);
    press_kana(key_p, 12, 4030);
    expect_romaji("vuxyu");
    release_char(12, 4050);
    release_char(11, 4060);
    release_char(10, 4070);

    /* 4. Direct 3-key gairaion: L+V+K->uxi, L+V+J->tuxa, E+J+P->dhu, G+J+O->dixe */
    mock_reset();
    press_kana(key_l, 10, 4500);
    press_kana(key_v, 11, 4515);
    press_kana(key_k, 12, 4530);
    expect_romaji("uxi");
    release_char(12, 4550);
    release_char(11, 4560);
    release_char(10, 4570);

    mock_reset();
    press_kana(key_l, 10, 4700);
    press_kana(key_v, 11, 4715);
    press_kana(key_j, 12, 4730);
    expect_romaji("tuxa");
    release_char(12, 4750);
    release_char(11, 4760);
    release_char(10, 4770);

    mock_reset();
    press_kana(key_e, 10, 5000);
    press_kana(key_j, 11, 5015);
    press_kana(key_p, 12, 5030);
    expect_romaji("dhu");
    release_char(12, 5050);
    release_char(11, 5060);
    release_char(10, 5070);

    mock_reset();
    press_kana(key_g, 10, 5200);
    press_kana(key_j, 11, 5215);
    press_kana(key_o, 12, 5230);
    expect_romaji("dixe");
    release_char(12, 5250);
    release_char(11, 5260);
    release_char(10, 5270);

    /* 5. Symmetric D-row voiced yōon: G(っ/ち) + J(濁点R) + H(く/や) -> "dya" */
    mock_reset();
    press_kana(key_g, 10, 5500);
    press_kana(key_j, 11, 5515);
    press_kana(key_h, 12, 5530);
    expect_romaji("dya");
    release_char(12, 5550);
    release_char(11, 5560);
    release_char(10, 5570);

    /* 6. Kwa/Gwa rows AND coexistence with H+J binding combo:
     *    H+J+V -> "kuxa" (3-key beats H+J), H+J+F -> "guxa", H+V+. -> "kuxwa", H+F+. -> "guxwa" */
    mock_reset();
    press_kana(key_h, 10, 6000);
    press_kana(key_j, 11, 6015);
    press_kana(key_v, 12, 6030);
    expect_romaji("kuxa");
    release_char(12, 6050);
    release_char(11, 6060);
    release_char(10, 6070);

    mock_reset();
    press_kana(key_h, 10, 6200);
    press_kana(key_j, 11, 6215);
    press_kana(key_f, 12, 6230);
    expect_romaji("guxa");
    release_char(12, 6250);
    release_char(11, 6260);
    release_char(10, 6270);

    mock_reset();
    press_kana(key_h, 10, 6400);
    press_kana(key_v, 11, 6415);
    press_kana(key_dot, 12, 6430);
    expect_romaji("kuxwa");
    release_char(12, 6450);
    release_char(11, 6460);
    release_char(10, 6470);

    mock_reset();
    press_kana(key_h, 10, 6600);
    press_kana(key_f, 11, 6615);
    press_kana(key_dot, 12, 6630);
    expect_romaji("guxwa");
    release_char(12, 6650);
    release_char(11, 6660);
    release_char(10, 6670);

    /* 7. H+J (2-key unshifted) invokes &cdis_src 1 binding (press + release);
     *    shifted Space+H+J emits "yano" without invoking binding. */
    mock_reset();
    press_kana(key_h, 10, 7000);
    press_kana(key_j, 11, 7015);
    release_char(11, 7040);
    release_char(10, 7050);
    CHECK(mock_event_count == 2, "H+J taps binding (press+release), got %d", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[0].behavior_dev != NULL &&
              strcmp(mock_event_log[0].behavior_dev, "cdis_src") == 0 &&
              mock_event_log[0].value == 1,
          "H+J pressed &cdis_src 1");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[1].behavior_dev != NULL &&
              strcmp(mock_event_log[1].behavior_dev, "cdis_src") == 0 &&
              mock_event_log[1].value == 1,
          "H+J released &cdis_src 1");

    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 7500);
    press_kana(key_h, 10, 7510);
    press_kana(key_j, 11, 7520);
    release_char(11, 7540);
    release_char(10, 7550);
    release_thumb(CHORDIS_SHIFT_0, 30, 7560);
    expect_romaji("yano");

    /* 8. V+M (2-key unshifted) emits raw RET; shifted Space+V+M emits ",." */
    mock_reset();
    press_kana(key_v, 10, 8000);
    press_kana(key_m, 11, 8015);
    release_char(11, 8040);
    release_char(10, 8050);
    CHECK(mock_event_count == 2, "V+M emits RET press+release, got %d", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[0].value == RET,
          "V+M emitted RET press");
    CHECK(mock_event_log[1].kind == MOCK_EVT_KEYCODE_RELEASE &&
              mock_event_log[1].value == RET,
          "V+M emitted RET release");

    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 8500);
    press_kana(key_v, 10, 8510);
    press_kana(key_m, 11, 8520);
    release_char(11, 8540);
    release_char(10, 8550);
    release_thumb(CHORDIS_SHIFT_0, 30, 8560);
    CHECK(mock_event_count == 4, "shifted V+M emits ',' and '.' (4 events), got %d", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[0].value ==
                  ZMK_HID_USAGE(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_COMMA_AND_LESS_THAN),
          "shifted V+M emitted ','");
    CHECK(mock_event_log[2].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[2].value ==
                  ZMK_HID_USAGE(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_PERIOD_AND_GREATER_THAN),
          "shifted V+M emitted '.'");
    TEST_END();
}

/* ── Thumb shift mode: oneshot (NICOLA-conformant) & continuous 5.7 ── */

static void test_oneshot_prefix_s5_and_no_continuous_shift(void) {
    TEST_BEGIN("oneshot: prefix buffers in S5, consumes thumb, no continuous shift");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    /* Non-combo-candidate kana: unshifted="ne", shift0="so", shift1="me" */
    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };
    uint32_t k2[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_NU, KANA_NO, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(k1, 10, 20);
    CHECK(mock_event_count == 0, "oneshot prefix char must buffer in S5 (not immediate)");

    release_char(10, 50);
    expect_romaji("so");

    /* Thumb is STILL physically held, but consumed: next char must NOT shift. */
    press_kana(k2, 11, 70);
    CHECK(mock_event_count == 4, "2nd char enters CHAR_WAIT, not shifted by consumed thumb");
    CHECK(mock_fire_pending_timer(), "2nd char timeout should fire");
    expect_romaji("sona");

    /* Releasing consumed thumb must not emit tap. */
    int before_rel = mock_event_count;
    release_thumb(CHORDIS_SHIFT_0, 30, 200);
    CHECK(mock_event_count == before_rel, "consumed thumb release must be silent");
    TEST_END();
}

static void test_oneshot_s5_second_char_and_timeout(void) {
    TEST_BEGIN("oneshot: S5 + 2nd char commits 1st shifted and buffers 2nd in CHAR_WAIT");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };
    uint32_t k2[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_NU, KANA_NO, KANA_NONE, KANA_NONE };

    /* 1. S5 + M2 ON -> M1+O1 shifted, M2 enters CHAR_WAIT and can still Postfix-pair. */
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(k1, 10, 20);
    CHECK(mock_event_count == 0, "M1 buffered in S5");
    press_kana(k2, 11, 40);
    expect_romaji("so");
    press_thumb(CHORDIS_SHIFT_1, 31, 60); /* Postfix on M2 while O1 still held */
    release_thumb(CHORDIS_SHIFT_1, 31, 90);
    expect_romaji("sono");
    release_thumb(CHORDIS_SHIFT_0, 30, 100);
    expect_romaji("sono");

    /* 2. S5 timeout -> commits shifted and consumes thumb. */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 200);
    press_kana(k1, 10, 220);
    CHECK(mock_event_count == 0, "M1 buffered before S5 timeout");
    CHECK(mock_fire_pending_timer(), "S5 timeout should fire");
    expect_romaji("so");
    press_kana(k2, 11, 350); /* O1 still held, but consumed */
    CHECK(mock_fire_pending_timer(), "M2 unshifted timeout should fire");
    expect_romaji("sona");
    release_thumb(CHORDIS_SHIFT_0, 30, 500);
    expect_romaji("sona");
    TEST_END();
}

static void test_oneshot_process_b_repartition_and_tiebreak(void) {
    TEST_BEGIN("oneshot: 5.6 Process B (t1>t2 reallocates, t1<=t2 keeps M1+O1)");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };

    /* 1. t1 > t2 (60 > 20): O1 taps, M1 pairs with O2 in CHAR_THUMB_WAIT. */
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(k1, 10, 60);
    press_thumb(CHORDIS_SHIFT_1, 31, 80);
    CHECK(mock_event_count == 2 &&
          mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "expected O1 tap immediately when t1 > t2");
    release_thumb(CHORDIS_SHIFT_1, 31, 110);
    int off = expect_romaji_at(2, "me");
    CHECK(off == mock_event_count, "expected M1 shifted by O2");
    release_thumb(CHORDIS_SHIFT_0, 30, 120);
    CHECK(mock_event_count == off, "O1 already consumed -> no duplicate tap");

    /* 2. Exact tie t1 == t2 (40 == 40): NICOLA 5.4.2 / spec 5.6 keeps M1+O1. */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 200);
    press_kana(k1, 10, 240);
    press_thumb(CHORDIS_SHIFT_1, 31, 280);
    expect_romaji("so");
    release_thumb(CHORDIS_SHIFT_0, 30, 290);
    expect_romaji("so");
    release_thumb(CHORDIS_SHIFT_1, 31, 300);
    CHECK(mock_event_count == 6 &&
          mock_event_log[4].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[5].kind == MOCK_EVT_BINDING_RELEASE,
          "O2 remains unused and taps on release when t1 == t2");
    TEST_END();
}

static void test_oneshot_slow_prefix_protected_from_process_b_and_d(void) {
    TEST_BEGIN("oneshot: 6.1 slow prefix (t1>=timeout-ms) immune to Process B and D");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };

    /* 1. Slow prefix (t1=250 >= 100) + O2 (t2=20): must NOT reallocate to O2. */
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(k1, 10, 250);
    press_thumb(CHORDIS_SHIFT_1, 31, 270);
    expect_romaji("so");
    release_thumb(CHORDIS_SHIFT_1, 31, 300);
    CHECK(mock_event_count == 6 &&
          mock_event_log[4].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[5].kind == MOCK_EVT_BINDING_RELEASE,
          "O2 starts fresh THUMB_HELD and taps");
    release_thumb(CHORDIS_SHIFT_0, 30, 310);

    /* 2. Slow prefix (t1=250 >= 100) + short O1 OFF overlap (t2=10 < 20):
     *    must commit shifted, NOT sequential tap+unshifted. */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 500);
    press_kana(k1, 10, 750);
    release_thumb(CHORDIS_SHIFT_0, 30, 760);
    expect_romaji("so");
    release_char(10, 800);
    expect_romaji("so");
    TEST_END();
}

static void test_oneshot_process_d_sequential_and_postfix_chain(void) {
    TEST_BEGIN("oneshot: 5.4 Process D sequential rollover and Postfix chaining");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };

    /* 1. O1(0) -> M1(60) -> O1 OFF(70): t1=60 < 100, t2=10 < 20 -> sequential. */
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_kana(k1, 10, 60);
    release_thumb(CHORDIS_SHIFT_0, 30, 70);
    CHECK(mock_event_count == 2 &&
          mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "Process D sequential emits O1 tap immediately");
    CHECK(mock_fire_pending_timer(), "M1 stays in CHAR_WAIT and times out unshifted");
    int off = expect_romaji_at(2, "ne");
    CHECK(off == mock_event_count, "expected Space then unshifted ne");

    /* 2. Sequential Space -> Postfix shifted char: O1(200)->M1(260)->O1 OFF(270)->O2(290). */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 200);
    press_kana(k1, 10, 260);
    release_thumb(CHORDIS_SHIFT_0, 30, 270); /* Space, M1 stays in CHAR_WAIT */
    press_thumb(CHORDIS_SHIFT_1, 31, 290);   /* Postfix pairs M1+O2 */
    release_thumb(CHORDIS_SHIFT_1, 31, 330);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "expected Space first");
    off = expect_romaji_at(2, "me");
    CHECK(off == mock_event_count, "expected Space then O2-shifted me");

    /* 3. Simultaneous overlap: O1(500)->M1(520)->O1 OFF(570): t1=20, t2=50 -> shifted. */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 500);
    press_kana(k1, 10, 520);
    release_thumb(CHORDIS_SHIFT_0, 30, 570);
    expect_romaji("so");
    release_char(10, 600);
    expect_romaji("so");
    TEST_END();
}

static void test_oneshot_postfix_consumes_thumb_and_d1_gt_d2_enters_s5(void) {
    TEST_BEGIN("oneshot: Postfix consumes thumb; 5.3 d1<=d2 and d1>d2 S5 behavior");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };
    uint32_t k2[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_NU, KANA_NO, KANA_NONE, KANA_NONE };

    /* 1. Postfix timeout consumes thumb: next char while thumb held is unshifted. */
    press_kana(k1, 10, 0);
    press_thumb(CHORDIS_SHIFT_0, 30, 30);
    CHECK(mock_fire_pending_timer(), "CHAR_THUMB_WAIT timeout should fire");
    expect_romaji("so");
    press_kana(k2, 11, 150);
    CHECK(mock_fire_pending_timer(), "next char must be unshifted after consumed Postfix thumb");
    expect_romaji("sona");
    release_thumb(CHORDIS_SHIFT_0, 30, 300);
    expect_romaji("sona");

    /* 2. 5.3 d1 <= d2 consumes thumb: after M2 resolves, M3 while O1 still held is unshifted. */
    mock_reset();
    press_kana(k1, 10, 400);
    press_thumb(CHORDIS_SHIFT_0, 30, 420); /* d1 = 20 */
    press_kana(k2, 11, 470);               /* d2 = 50 -> M1+O1 ("so"), M2 -> CHAR_WAIT */
    expect_romaji("so");
    CHECK(mock_fire_pending_timer(), "M2 commits unshifted");
    expect_romaji("sona");
    press_kana(k1, 12, 600);               /* O1 still held, must NOT shift */
    CHECK(mock_fire_pending_timer(), "M3 commits unshifted");
    expect_romaji("sonane");
    release_thumb(CHORDIS_SHIFT_0, 30, 750);
    expect_romaji("sonane");

    /* 3. 5.3 d1 > d2 enters S5 (THUMB_CHAR_WAIT) so M2 is buffered, not immediate. */
    mock_reset();
    press_kana(k1, 10, 900);
    press_thumb(CHORDIS_SHIFT_0, 30, 960); /* d1 = 60 */
    press_kana(k2, 11, 980);               /* d2 = 20 -> M1 unshifted ("ne"), M2+O1 -> S5 */
    expect_romaji("ne");                   /* M2 not emitted yet! */
    release_char(11, 1010);
    expect_romaji("nenu");
    release_thumb(CHORDIS_SHIFT_0, 30, 1020);
    expect_romaji("nenu");
    TEST_END();
}

static void test_oneshot_multi_thumb_rollover(void) {
    TEST_BEGIN("oneshot: S3+O2 and S4+O2 rollover emit expected taps and shifts");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };
    uint32_t k2[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_NU, KANA_NO, KANA_NONE, KANA_NONE };

    /* 1. S3 + O2 -> O1 taps immediately, O2 shifts next char. */
    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_thumb(CHORDIS_SHIFT_1, 31, 20);
    CHECK(mock_event_count == 2 &&
          mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "S3 + O2 emits O1 tap");
    press_kana(k1, 10, 40);
    release_char(10, 60);
    int off = expect_romaji_at(2, "me");
    CHECK(off == mock_event_count, "expected Space then O2-shifted me");
    release_thumb(CHORDIS_SHIFT_0, 30, 70);
    release_thumb(CHORDIS_SHIFT_1, 31, 80);
    CHECK(mock_event_count == off, "no extra taps on thumb releases");

    /* 2. S4 + O2 -> commits M1+O1, O2 shifts M2 cleanly. */
    mock_reset();
    press_kana(k1, 10, 200);
    press_thumb(CHORDIS_SHIFT_0, 30, 220); /* S4 */
    press_thumb(CHORDIS_SHIFT_1, 31, 240); /* commits M1+O1 ("so"), O2 -> S3 */
    expect_romaji("so");
    press_kana(k2, 11, 260);               /* S5 with O2 */
    release_char(11, 280);
    expect_romaji("sono");
    release_thumb(CHORDIS_SHIFT_0, 30, 290);
    release_thumb(CHORDIS_SHIFT_1, 31, 300);
    expect_romaji("sono");
    TEST_END();
}

static void test_continuous_space_before_shifted_char_order(void) {
    TEST_BEGIN("continuous: unused O1 + O2 + char preserves Space -> shifted order");
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_CONTINUOUS);

    uint32_t k1[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_SO, KANA_ME, KANA_NONE, KANA_NONE };

    press_thumb(CHORDIS_SHIFT_0, 30, 0);
    press_thumb(CHORDIS_SHIFT_1, 31, 10); /* emits O1 tap, switches active to O2 */
    press_kana(k1, 10, 20);               /* shifted by O2 -> "me" */
    release_thumb(CHORDIS_SHIFT_0, 30, 30);
    release_thumb(CHORDIS_SHIFT_1, 31, 40);

    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE,
          "expected Space first");
    int off = expect_romaji_at(2, "me");
    CHECK(off == mock_event_count, "expected Space then shifted me");
    TEST_END();
}

/* ── Multi-layout & combo-set scope isolation tests ──────────── */

static void test_multi_layout_nicola_vs_naginata_and_combo_isolation(void) {
    TEST_BEGIN("multi-layout: NICOLA oneshot vs Naginata continuous + combo isolation");

    /* Register combos in set 1 & set 2 so set 0 (used by legacy single-layout
     * tests) is untouched. */
    chordis_register_char_combo3_in_set(1, KANA_KI, KANA_YA, KANA_NONE, KANA_KYA,
                                        CHORDIS_COMBO_MATCH_INHERIT);
    chordis_register_char_combo3_in_set(2, KANA_KI, KANA_YO, KANA_NONE, KANA_KYO,
                                        CHORDIS_COMBO_MATCH_INHERIT);

    struct chordis_timing_config base = chordis_engine_get_global_timing_for_test();
    struct chordis_layout_config layouts[2] = { 0 };
    /* Layer 1: Naginata-like (continuous, sets 1|2, timeout=100) */
    layouts[0].layer_mask = (1u << 1);
    layouts[0].combo_set_mask = (1u << 1) | (1u << 2);
    layouts[0].timing = base;
    layouts[0].timing.thumb_shift_mode = CHORDIS_THUMB_SHIFT_CONTINUOUS;
    layouts[0].timing.timeout_ms = 100;
    /* Layer 2: NICOLA-like (oneshot, no combos, timeout=80) */
    layouts[1].layer_mask = (1u << 2);
    layouts[1].combo_set_mask = 0u;
    layouts[1].timing = base;
    layouts[1].timing.thumb_shift_mode = CHORDIS_THUMB_SHIFT_ONESHOT;
    layouts[1].timing.timeout_ms = 80;

    chordis_engine_set_layouts_for_test(layouts, 2);

    uint32_t k_ki[CHORDIS_KANA_SLOTS] = { KANA_KI, KANA_GI, KANA_NO, KANA_NONE, KANA_NONE };
    uint32_t k_ya[CHORDIS_KANA_SLOTS] = { KANA_KU, KANA_YA, KANA_RU, KANA_NONE, KANA_NONE };
    uint32_t k_yo[CHORDIS_KANA_SLOTS] = { KANA_RU, KANA_YO, KANA_MA, KANA_NONE, KANA_NONE };

    /* 1. On Layer 1 (Naginata): KI+YA -> kya, KI+YO -> kyo, continuous prefix */
    chordis_set_active_layer(1);
    press_kana(k_ki, 10, 0);
    press_kana(k_ya, 11, 10);
    release_char(11, 30);
    release_char(10, 40);
    expect_romaji("kya");

    mock_reset();
    press_kana(k_ki, 10, 100);
    press_kana(k_yo, 11, 110);
    release_char(11, 130);
    release_char(10, 140);
    expect_romaji("kyo");

    /* Continuous prefix thumb shifts 2 non-combo chars immediately. */
    mock_reset();
    uint32_t k_a[CHORDIS_KANA_SLOTS] = { KANA_A, KANA_I, KANA_U, KANA_NONE, KANA_NONE };
    uint32_t k_e[CHORDIS_KANA_SLOTS] = { KANA_E, KANA_O, KANA_KA, KANA_NONE, KANA_NONE };
    press_thumb(CHORDIS_SHIFT_0, 30, 200);
    press_kana(k_a, 12, 220);
    release_char(12, 230);
    press_kana(k_e, 13, 240);
    release_char(13, 250);
    release_thumb(CHORDIS_SHIFT_0, 30, 260);
    expect_romaji("io");

    /* 2. Switch to Layer 2 (NICOLA): combos must NOT fire AND KI must remain a
     * plain char (accepts postfix thumb after release within 80ms timeout). */
    mock_reset();
    chordis_set_active_layer(2);
    press_kana(k_ki, 10, 400);
    release_char(10, 415); /* Must NOT commit immediately as combo candidate */
    CHECK(mock_event_count == 0, "NICOLA KI stays in CHAR_WAIT after release");
    press_thumb(CHORDIS_SHIFT_1, 31, 450); /* Postfix right thumb at +50ms (< 80ms) */
    release_thumb(CHORDIS_SHIFT_1, 31, 470);
    expect_romaji("no");

    /* KI+YA pressed together on Layer 2 must NOT form kya; emits plain ki + ku. */
    mock_reset();
    press_kana(k_ki, 10, 600);
    press_kana(k_ya, 11, 610);
    release_char(11, 630);
    release_char(10, 640);
    mock_advance_time(760);
    expect_romaji("kiku");

    /* Layer 2 timeout_ms=80: postfix thumb at +85ms is too late -> standalone + thumb tap. */
    mock_reset();
    press_kana(k_ki, 10, 900);
    release_char(10, 910);
    mock_advance_time(985); /* fires timeout at 980 */
    expect_romaji("ki");
    press_thumb(CHORDIS_SHIFT_0, 30, 985);
    release_thumb(CHORDIS_SHIFT_0, 30, 1005);
    CHECK(mock_event_count == 6 &&
          mock_event_log[4].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[5].kind == MOCK_EVT_BINDING_RELEASE,
          "NICOLA 80ms timeout expired before 985ms thumb");

    /* Layer 2 oneshot: prefix thumb shifts only 1st char, 2nd char is unshifted. */
    mock_reset();
    press_thumb(CHORDIS_SHIFT_0, 30, 1200);
    press_kana(k_a, 12, 1220);
    CHECK(mock_event_count == 0, "oneshot buffers 1st char in S5");
    release_char(12, 1240);
    expect_romaji("i");
    press_kana(k_e, 13, 1260);
    release_char(13, 1280);
    release_thumb(CHORDIS_SHIFT_0, 30, 1290);
    mock_advance_time(1400);
    expect_romaji("ie");

    TEST_END();
}

static void test_multi_layout_shared_combo_set_and_match_mode(void) {
    TEST_BEGIN("multi-layout: shared combo-set respects per-layout default-combo-match-mode");

    chordis_register_char_combo3_in_set(3, KANA_KI, KANA_YA, KANA_NONE, KANA_KYA,
                                        CHORDIS_COMBO_MATCH_INHERIT);

    struct chordis_timing_config base = chordis_engine_get_global_timing_for_test();
    struct chordis_layout_config layouts[2] = { 0 };
    /* Layer 1: ANY_FACE -> KI(face0) + YA(face1 on H) matches unshifted */
    layouts[0].layer_mask = (1u << 1);
    layouts[0].combo_set_mask = (1u << 3);
    layouts[0].timing = base;
    layouts[0].timing.default_combo_match_mode = CHORDIS_COMBO_MATCH_ANY_FACE;
    /* Layer 2: same combo set 3, but UNSHIFTED_ONLY -> face1 YA does NOT match */
    layouts[1].layer_mask = (1u << 2);
    layouts[1].combo_set_mask = (1u << 3);
    layouts[1].timing = base;
    layouts[1].timing.default_combo_match_mode = CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY;

    chordis_engine_set_layouts_for_test(layouts, 2);

    uint32_t k_ki[CHORDIS_KANA_SLOTS] = { KANA_KI, KANA_NE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_h[CHORDIS_KANA_SLOTS]  = { KANA_KU, KANA_YA, KANA_NONE, KANA_NONE, KANA_NONE };

    chordis_set_active_layer(1);
    press_kana(k_ki, 10, 0);
    press_kana(k_h, 11, 10);
    release_char(11, 30);
    release_char(10, 40);
    expect_romaji("kya");

    mock_reset();
    chordis_set_active_layer(2);
    press_kana(k_ki, 10, 200);
    press_kana(k_h, 11, 210);
    release_char(11, 230);
    release_char(10, 240);
    mock_advance_time(360);
    expect_romaji("kiku");

    TEST_END();
}

static void test_multi_layout_zmk_layer_switch_auto_flush_and_fallback(void) {
    TEST_BEGIN("multi-layout: event.layer switch auto-flushes old layout & unregistered falls back");

    chordis_register_char_combo3_in_set(4, KANA_KI, KANA_YA, KANA_NONE, KANA_KYA,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);

    struct chordis_timing_config base = chordis_engine_get_global_timing_for_test();
    struct chordis_layout_config layouts[2] = { 0 };
    layouts[0].layer_mask = (1u << 1);
    layouts[0].combo_set_mask = (1u << 4);
    layouts[0].timing = base;
    layouts[1].layer_mask = (1u << 2);
    layouts[1].combo_set_mask = 0u;
    layouts[1].timing = base;
    layouts[1].timing.thumb_shift_mode = CHORDIS_THUMB_SHIFT_ONESHOT;

    chordis_engine_set_layouts_for_test(layouts, 2);

    uint32_t k_ki[CHORDIS_KANA_SLOTS] = { KANA_KI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ya[CHORDIS_KANA_SLOTS] = { KANA_YA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };

    /* Press KI on layer 1 (without calling chordis_set_active_layer, simulating &to). */
    struct zmk_behavior_binding_event ev1 = { .layer = 1, .position = 10, .timestamp = 0 };
    mock_set_time(0);
    chordis_on_char_pressed(k_ki, ev1, NULL);
    CHECK(mock_event_count == 0, "KI buffered on layer 1");

    /* Next press arrives from layer 2: old layer 1 KI must flush standalone, NOT combo into kya. */
    struct zmk_behavior_binding_event ev2 = { .layer = 2, .position = 11, .timestamp = 15 };
    mock_set_time(15);
    chordis_on_char_pressed(k_ya, ev2, NULL);
    expect_romaji("ki");
    release_char(10, 25);
    release_char(11, 35);
    mock_advance_time(150);
    expect_romaji("kiya");

    /* Unregistered layer 5 falls back to global defaults with combos disabled. */
    mock_reset();
    struct zmk_behavior_binding_event u1 = { .layer = 5, .position = 10, .timestamp = 300 };
    struct zmk_behavior_binding_event u2 = { .layer = 5, .position = 11, .timestamp = 310 };
    mock_set_time(300);
    chordis_on_char_pressed(k_ki, u1, NULL);
    mock_set_time(310);
    chordis_on_char_pressed(k_ya, u2, NULL);
    release_char(11, 325);
    release_char(10, 335);
    mock_advance_time(450);
    expect_romaji("kiya");

    TEST_END();
}

static void test_multi_layout_per_layout_hold_tap_defaults(void) {
    TEST_BEGIN("multi-layout: per-layout hold-tap defaults override global");

    struct chordis_timing_config base = chordis_engine_get_global_timing_for_test();
    struct chordis_layout_config layouts[2] = { 0 };
    /* Layer 1: fast tapping-term = 120ms */
    layouts[0].layer_mask = (1u << 1);
    layouts[0].combo_set_mask = 0u;
    layouts[0].timing = base;
    layouts[0].timing.default_tapping_term_ms = 120;
    /* Layer 2: slow tapping-term = 260ms */
    layouts[1].layer_mask = (1u << 2);
    layouts[1].combo_set_mask = 0u;
    layouts[1].timing = base;
    layouts[1].timing.default_tapping_term_ms = 260;

    chordis_engine_set_layouts_for_test(layouts, 2);

    uint32_t k_si[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    struct chordis_hold_config hold = {
        .binding = { .behavior_dev = "kp", .param1 = LSHFT, .param2 = 0 },
        .flavor = CHORDIS_HT_FLAVOR_INHERIT,
        .tapping_term_ms = 0, /* inherit from layout */
    };

    /* Layer 1: held 130ms -> resolves to HOLD (> 120ms) */
    chordis_set_active_layer(1);
    struct zmk_behavior_binding_event p1 = { .layer = 1, .position = 10, .timestamp = 0 };
    mock_set_time(0);
    chordis_on_char_pressed(k_si, p1, &hold);
    mock_advance_time(130);
    CHECK(mock_event_count == 1 &&
          mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
          mock_event_log[0].value == LSHFT,
          "layer 1 resolved HOLD at 130ms (layout tt=120)");
    release_char(10, 150);

    /* Layer 2: held 130ms -> still TAP (< 260ms) */
    mock_reset();
    chordis_set_active_layer(2);
    struct zmk_behavior_binding_event p2 = { .layer = 2, .position = 10, .timestamp = 500 };
    mock_set_time(500);
    chordis_on_char_pressed(k_si, p2, &hold);
    mock_advance_time(630);
    CHECK(mock_event_count == 0, "layer 2 still undecided at 130ms (layout tt=260)");
    release_char(10, 640);
    mock_advance_time(760);
    expect_romaji("si");

    TEST_END();
}

static void test_combo_set_priority_override_cancel_and_cache(void) {
    TEST_BEGIN("multi-layout: combo-sets first-listed priority, KANA_NONE cancel, and cache reuse");

    /* Shared set 6:
     *  - 2-key override target: WA + WO -> WI (ANY_FACE)
     *  - 2-key cancel target:   WE + WO2 -> VA (UNSHIFTED_ONLY)
     *  - 2-stage chain:         NU + NE -> GA,  GA + NO -> GYA
     *  - 3-key override target: HA + HI + HU -> TI2
     *  - 3-key cancel target:   HE + HO + MA -> FI
     */
    chordis_register_char_combo3_in_set(6, KANA_WA, KANA_WO, KANA_NONE, KANA_WI,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);
    chordis_register_char_combo3_in_set(6, KANA_WE, KANA_WO2, KANA_NONE, KANA_VA,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(6, KANA_NU, KANA_NE, KANA_NONE, KANA_GA,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(6, KANA_GA, KANA_NO, KANA_NONE, KANA_GYA,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(6, KANA_HA, KANA_HI, KANA_HU, KANA_TI2,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(6, KANA_HE, KANA_HO, KANA_MA, KANA_FI,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);

    /* Higher-priority override set 7 (higher set_id placed FIRST in combo_set_order):
     *  - Override WA + WO (reversed order, narrowed to UNSHIFTED_ONLY) -> KANA_RYU
     *  - Cancel WE + WO2 -> KANA_NONE
     *  - Override chain stage 1 NU + NE -> KANA_ZA (breaks GA + NO chain)
     *  - Override 3-key HU + HA + HI (reordered) -> KANA_DI2
     *  - Cancel 3-key MA + HE + HO (reordered) -> KANA_NONE
     */
    chordis_register_char_combo3_in_set(7, KANA_WO, KANA_WA, KANA_NONE, KANA_RYU,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(7, KANA_WO2, KANA_WE, KANA_NONE, KANA_NONE,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);
    chordis_register_char_combo3_in_set(7, KANA_NE, KANA_NU, KANA_NONE, KANA_ZA,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(7, KANA_HU, KANA_HA, KANA_HI, KANA_DI2,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(7, KANA_MA, KANA_HE, KANA_HO, KANA_NONE,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);

    struct chordis_timing_config base = chordis_engine_get_global_timing_for_test();
    struct chordis_layout_config layouts[2] = { 0 };
    static const uint8_t order_l1[] = { 7, 6 };
    static const uint8_t order_l2[] = { 6 };

    /* Layer 1: override set 7 first, then shared set 6 */
    layouts[0].layer_mask = (1u << 1);
    layouts[0].combo_set_mask = (1u << 7) | (1u << 6);
    layouts[0].combo_set_order = order_l1;
    layouts[0].combo_set_count = 2;
    layouts[0].timing = base;
    /* Layer 2: shared set 6 only */
    layouts[1].layer_mask = (1u << 2);
    layouts[1].combo_set_mask = (1u << 6);
    layouts[1].combo_set_order = order_l2;
    layouts[1].combo_set_count = 1;
    layouts[1].timing = base;

    chordis_engine_set_layouts_for_test(layouts, 2);

    uint32_t k_wa[CHORDIS_KANA_SLOTS]  = { KANA_WA,  KANA_WO,  KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_wo[CHORDIS_KANA_SLOTS]  = { KANA_WO,  KANA_WA,  KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_we[CHORDIS_KANA_SLOTS]  = { KANA_WE,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_wo2[CHORDIS_KANA_SLOTS] = { KANA_WO2, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_nu[CHORDIS_KANA_SLOTS]  = { KANA_NU,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ne[CHORDIS_KANA_SLOTS]  = { KANA_NE,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_no[CHORDIS_KANA_SLOTS]  = { KANA_NO,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ha[CHORDIS_KANA_SLOTS]  = { KANA_HA,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_hi[CHORDIS_KANA_SLOTS]  = { KANA_HI,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_hu[CHORDIS_KANA_SLOTS]  = { KANA_HU,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_he[CHORDIS_KANA_SLOTS]  = { KANA_HE,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ho[CHORDIS_KANA_SLOTS]  = { KANA_HO,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ma[CHORDIS_KANA_SLOTS]  = { KANA_MA,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };

    /* 1. Layer 1: override WA+WO -> RYU unshifted, and does NOT leak shared ANY_FACE when shifted */
    chordis_set_active_layer(1);
    uint32_t rebuilds_before = chordis_engine_get_combo_index_rebuild_count_for_test();
    press_kana(k_wa, 10, 0);
    press_kana(k_wo, 11, 10);
    release_char(11, 25);
    release_char(10, 35);
    expect_romaji("ryu");
    uint32_t rebuilds_after_l1 = chordis_engine_get_combo_index_rebuild_count_for_test();
    CHECK(rebuilds_after_l1 == rebuilds_before + 1,
          "first use of layout 1 rebuilds combo index once (got %u -> %u)",
          rebuilds_before, rebuilds_after_l1);

    mock_reset();
    press_thumb(CHORDIS_SIDE_LEFT, 40, 100);
    press_kana(k_wa, 10, 110);
    press_kana(k_wo, 11, 120);
    release_char(11, 135);
    release_char(10, 145);
    release_thumb(CHORDIS_SIDE_LEFT, 40, 160);
    expect_romaji("wowa"); /* shifted WA/WO emits shift faces, NOT shadowed WI */

    /* 2. Layer 1: cancelled WE+WO2 emits standalone keys AND WE is no longer a combo candidate */
    mock_reset();
    press_kana(k_we, 10, 300);
    release_char(10, 320);
    /* Plain non-combo key waits for timeout_ms (100ms) after release, NOT immediate flush on release! */
    CHECK(mock_event_count == 0,
          "cancelled combo key WE acts as plain char (no immediate release flush)");
    mock_advance_time(450);
    expect_romaji("uxe");

    mock_reset();
    press_kana(k_we, 10, 500);
    press_kana(k_wo2, 11, 510);
    release_char(11, 525);
    release_char(10, 535);
    mock_advance_time(650);
    expect_romaji("uxeuxo");

    /* 3. Layer 1: overridden stage-1 NU+NE -> ZA breaks GA+NO chain (NU+NO does not hold pending) */
    mock_reset();
    press_kana(k_nu, 10, 800);
    press_kana(k_no, 11, 810);
    expect_romaji("nu"); /* NU flushed immediately when NO arrives -> no broken potential chain */
    release_char(11, 825);
    release_char(10, 835);
    mock_advance_time(950);
    expect_romaji("nuno");

    /* 4. Layer 1: direct 3-key override (HA+HI+HU -> DI2) and cancellation (HE+HO+MA -> none) */
    mock_reset();
    press_kana(k_ha, 10, 1100);
    press_kana(k_hi, 11, 1110);
    press_kana(k_hu, 12, 1120);
    release_char(12, 1135);
    release_char(11, 1145);
    release_char(10, 1155);
    expect_romaji("dhi");

    mock_reset();
    press_kana(k_he, 10, 1300);
    press_kana(k_ho, 11, 1310);
    expect_romaji("he"); /* cancelled 3-key does NOT hold HE+HO pending */
    press_kana(k_ma, 12, 1320);
    expect_romaji("heho");
    release_char(12, 1335);
    release_char(11, 1345);
    release_char(10, 1355);
    mock_advance_time(1500);
    expect_romaji("hehoma");

    /* 5. Cache retention: Layer 1 -> ASCII (clear active layer) -> Layer 1 causes ZERO rebuilds */
    chordis_clear_active_layer();
    chordis_set_active_layer(1);
    mock_reset();
    press_kana(k_wa, 10, 1700);
    press_kana(k_wo, 11, 1710);
    release_char(11, 1725);
    release_char(10, 1735);
    expect_romaji("ryu");
    CHECK(chordis_engine_get_combo_index_rebuild_count_for_test() == rebuilds_after_l1,
          "ASCII round-trip on same layout reuses cached combo index (rebuilds=%u vs %u)",
          chordis_engine_get_combo_index_rebuild_count_for_test(), rebuilds_after_l1);

    /* 6. Layer 2: shared set 6 remains completely unaffected and triggers 1 rebuild */
    chordis_set_active_layer(2);
    mock_reset();
    press_kana(k_wa, 10, 2000);
    press_kana(k_wo, 11, 2010);
    release_char(11, 2025);
    release_char(10, 2035);
    expect_romaji("uxi");
    CHECK(chordis_engine_get_combo_index_rebuild_count_for_test() == rebuilds_after_l1 + 1,
          "switching to layout 2 rebuilds combo index once");

    /* Layer 2: WE+WO2 still active (and WE flushes on release as combo candidate) */
    mock_reset();
    press_kana(k_we, 10, 2200);
    press_kana(k_wo2, 11, 2210);
    release_char(11, 2225);
    release_char(10, 2235);
    expect_romaji("va");

    /* Layer 2: NU+NE+NO 2-stage chain -> GYA still works */
    mock_reset();
    press_kana(k_nu, 10, 2400);
    press_kana(k_no, 11, 2410);
    CHECK(mock_event_count == 0, "layer 2 holds NU+NO as potential chain");
    press_kana(k_ne, 12, 2420);
    release_char(12, 2435);
    release_char(11, 2445);
    release_char(10, 2455);
    expect_romaji("gya");

    /* Layer 2: 3-key HA+HI+HU -> TI2 and HE+HO+MA -> FI still work */
    mock_reset();
    press_kana(k_ha, 10, 2600);
    press_kana(k_hi, 11, 2610);
    press_kana(k_hu, 12, 2620);
    release_char(12, 2635);
    release_char(11, 2645);
    release_char(10, 2655);
    expect_romaji("thi");

    mock_reset();
    press_kana(k_he, 10, 2800);
    press_kana(k_ho, 11, 2810);
    press_kana(k_ma, 12, 2820);
    release_char(12, 2835);
    release_char(11, 2845);
    release_char(10, 2855);
    expect_romaji("fi");

    TEST_END();
}

static void test_combo_commit_on_press_and_safety_guards(void) {
    TEST_BEGIN("combo-commit-mode=on-press: eager commit, max-gap, HT and 3-key guards");

    /* Set 8: pure 2-key combos (results disjoint from operands) + 2-stage chain + direct 3-key */
    chordis_register_char_combo3_in_set(8, KANA_KA, KANA_KO, KANA_NONE, KANA_RA,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    chordis_register_char_combo3_in_set(8, KANA_KA, KANA_U, KANA_NONE, KANA_RI,
                                        CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY);
    /* 2-stage chain: SI + YO -> SYO, SYO + DAKUTEN_R -> ZYO */
    chordis_register_char_combo3_in_set(8, KANA_SI, KANA_YO, KANA_NONE, KANA_SYO,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);
    chordis_register_char_combo3_in_set(8, KANA_SYO, KANA_DAKUTEN_R, KANA_NONE, KANA_ZYO,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);
    /* Direct 3-key overlapping a 2-key combo: KU + A -> GA, KU + A + HANDAKUTEN_L -> KWA */
    chordis_register_char_combo3_in_set(8, KANA_KU, KANA_A, KANA_NONE, KANA_GA,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);
    chordis_register_char_combo3_in_set(8, KANA_KU, KANA_A, KANA_HANDAKUTEN_L, KANA_KWA,
                                        CHORDIS_COMBO_MATCH_ANY_FACE);

    struct chordis_timing_config t_press = chordis_engine_get_global_timing_for_test();
    t_press.combo_commit_mode = CHORDIS_COMBO_COMMIT_ON_PRESS;
    t_press.combo_max_gap_ms = 80;
    t_press.timeout_ms = 1;

    struct chordis_timing_config t_rel = chordis_engine_get_global_timing_for_test();
    t_rel.combo_commit_mode = CHORDIS_COMBO_COMMIT_ON_RELEASE;
    t_rel.combo_max_gap_ms = 80;

    static const uint8_t s8[] = { 8 };
    struct chordis_layout_config lays[2] = {
        { .layer_mask = 1u << 1, .combo_set_mask = 1u << 8,
          .combo_set_order = s8, .combo_set_count = 1, .timing = t_press },
        { .layer_mask = 1u << 2, .combo_set_mask = 1u << 8,
          .combo_set_order = s8, .combo_set_count = 1, .timing = t_rel },
    };
    chordis_engine_set_layouts_for_test(lays, 2);
    chordis_set_active_layer(1);

    const uint32_t k_ka[CHORDIS_KANA_SLOTS] = { KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_ko[CHORDIS_KANA_SLOTS] = { KANA_KO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_u[CHORDIS_KANA_SLOTS]  = { KANA_U,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_si[CHORDIS_KANA_SLOTS] = { KANA_SI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_yo[CHORDIS_KANA_SLOTS] = { KANA_YO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_dr[CHORDIS_KANA_SLOTS] = { KANA_A,  KANA_NONE, KANA_NONE, KANA_DAKUTEN_R, KANA_NONE };
    const uint32_t k_ku[CHORDIS_KANA_SLOTS] = { KANA_KU, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_hl[CHORDIS_KANA_SLOTS] = { KANA_KO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_L };

    /* 1. Pure 2-key combo emits IMMEDIATELY on 2nd press before any release,
     *    and keeping the 1st key held does NOT continuously shift a 3rd key. */
    mock_reset();
    press_kana(k_ka, 10, 100);
    CHECK(mock_event_count == 0, "1st key waits for combo partner");
    press_kana(k_ko, 11, 130);
    expect_romaji("ra"); /* emitted before any release! */
    /* Press 3rd key J(u) while D(ka) is still physically held -> standalone u, NOT ri */
    mock_reset();
    press_kana(k_u, 12, 160);
    release_char(12, 180);
    release_char(11, 190);
    release_char(10, 200);
    expect_romaji("u");

    /* 2. combo-max-gap-ms guards slow rollover under on-press */
    mock_reset();
    press_kana(k_ka, 10, 300);
    press_kana(k_ko, 11, 390); /* gap=90 > max_gap=80 -> commits ka, buffers ko */
    expect_romaji("ka");
    release_char(11, 410);
    release_char(10, 420);
    expect_romaji("kako");

    /* 3. Safety guard: 2-stage chain stage-1 (SI+YO -> SYO) does NOT eager-commit,
     *    allowing 3rd key DAKUTEN_R to produce ZYO */
    mock_reset();
    press_kana(k_si, 10, 500);
    press_kana(k_yo, 11, 520);
    CHECK(mock_event_count == 0, "chain stage-1 must stay pending under on-press");
    press_kana(k_dr, 12, 540);
    release_char(12, 560);
    release_char(11, 570);
    release_char(10, 580);
    expect_romaji("zyo");

    /* 4. Safety guard: 2-key combo that is a subset of a direct 3-key combo
     *    (KU+A -> GA vs KU+A+HANDAKUTEN_L -> KWA) stays pending for 3rd key */
    mock_reset();
    press_kana(k_ku, 10, 700);
    press_kana(k_dr, 11, 720); /* face0=KANA_A matches KU+A */
    CHECK(mock_event_count == 0, "direct-triple subset must stay pending under on-press");
    press_kana(k_hl, 12, 740);
    release_char(12, 760);
    release_char(11, 770);
    release_char(10, 780);
    expect_romaji("kuxa");

    /* 5. Safety guard: undecided hold-tap key does NOT eager-commit */
    mock_reset();
    press_kana_ht(k_ka, 10, 900, &hold_lshft_200);
    press_kana(k_ko, 11, 920);
    CHECK(mock_event_count == 0, "undecided HT must not eager-commit on 2nd press");
    release_char(10, 940);
    release_char(11, 960);
    expect_romaji("ra");

    /* 6. Per-layout isolation: layer 2 (on-release) stays buffered until release */
    chordis_set_active_layer(2);
    mock_reset();
    press_kana(k_ka, 10, 1100);
    press_kana(k_ko, 11, 1120);
    CHECK(mock_event_count == 0, "layer 2 (on-release) waits for release");
    release_char(11, 1140);
    release_char(10, 1150);
    expect_romaji("ra");

    TEST_END();
}

static void test_shingeta_preset_chords_and_rollover(void) {
    TEST_BEGIN("Shin-Geta: 6 char-shift keys, shift+shift pairs, numrow, rollover & on-press");

    /* Set 9: representative Shin-Geta unshifted-only 2-key combos covering all
     * 6 shift keys (D/K/S/L/I/O), shift+shift pairs, yōon, gairaion, and numrow. */
    chordis_register_char_combo3_in_set(9, KANA_I,  KANA_KA,     KANA_NONE, KANA_RE,       CHORDIS_COMBO_MATCH_INHERIT); /* K+D -> れ */
    chordis_register_char_combo3_in_set(9, KANA_I,  KANA_TO,     KANA_NONE, KANA_ZI,       CHORDIS_COMBO_MATCH_INHERIT); /* K+S -> じ */
    chordis_register_char_combo3_in_set(9, KANA_SI, KANA_KA,     KANA_NONE, KANA_O,        CHORDIS_COMBO_MATCH_INHERIT); /* L+D -> お */
    chordis_register_char_combo3_in_set(9, KANA_SI, KANA_TO,     KANA_NONE, KANA_SA,       CHORDIS_COMBO_MATCH_INHERIT); /* L+S -> さ */
    chordis_register_char_combo3_in_set(9, KANA_KA, KANA_KO,     KANA_NONE, KANA_YO,       CHORDIS_COMBO_MATCH_INHERIT); /* D+I -> よ */
    chordis_register_char_combo3_in_set(9, KANA_TO, KANA_KO,     KANA_NONE, KANA_DO,       CHORDIS_COMBO_MATCH_INHERIT); /* S+I -> ど */
    chordis_register_char_combo3_in_set(9, KANA_KA, KANA_GA,     KANA_NONE, KANA_MI,       CHORDIS_COMBO_MATCH_INHERIT); /* D+O -> み */
    chordis_register_char_combo3_in_set(9, KANA_TO, KANA_GA,     KANA_NONE, KANA_YA,       CHORDIS_COMBO_MATCH_INHERIT); /* S+O -> や */
    chordis_register_char_combo3_in_set(9, KANA_KO, KANA_RU,     KANA_NONE, KANA_KYA,      CHORDIS_COMBO_MATCH_INHERIT); /* I+V -> きゃ */
    chordis_register_char_combo3_in_set(9, KANA_GA, KANA_KI,     KANA_NONE, KANA_ZYA,      CHORDIS_COMBO_MATCH_INHERIT); /* O+C -> じゃ */
    chordis_register_char_combo3_in_set(9, KANA_SI, KEY_5,       KANA_NONE, KANA_SMALL_WA, CHORDIS_COMBO_MATCH_INHERIT); /* L+5 -> ゎ */
    chordis_register_char_combo3_in_set(9, KANA_KA, KEY_8,       KANA_NONE, KEY_LBKT,      CHORDIS_COMBO_MATCH_INHERIT); /* D+8 -> 「 */

    struct chordis_timing_config t_sg = chordis_engine_get_global_timing_for_test();
    t_sg.default_combo_match_mode = CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY;
    t_sg.timeout_ms = 1;
    t_sg.combo_max_gap_ms = 80;

    static const uint8_t s9[] = { 9 };
    struct chordis_layout_config lay = {
        .layer_mask = 1u << 1,
        .combo_set_mask = 1u << 9,
        .combo_set_order = s9,
        .combo_set_count = 1,
        .timing = t_sg,
    };
    chordis_engine_set_layouts_for_test(&lay, 1);
    chordis_set_active_layer(1);

    const uint32_t k_d[CHORDIS_KANA_SLOTS]  = { KANA_KA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_s[CHORDIS_KANA_SLOTS]  = { KANA_TO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_k[CHORDIS_KANA_SLOTS]  = { KANA_I,  KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_l[CHORDIS_KANA_SLOTS]  = { KANA_SI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_i[CHORDIS_KANA_SLOTS]  = { KANA_KO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_o[CHORDIS_KANA_SLOTS]  = { KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_v[CHORDIS_KANA_SLOTS]  = { KANA_RU, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_c[CHORDIS_KANA_SLOTS]  = { KANA_KI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_5[CHORDIS_KANA_SLOTS]  = { KEY_5,   KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_6[CHORDIS_KANA_SLOTS]  = { KEY_6,   KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    const uint32_t k_8[CHORDIS_KANA_SLOTS]  = { KEY_8,   KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };

    /* 1. Shift+shift pairs work in both press orders: D+K -> れ, K+S -> じ, D+L -> お, S+L -> さ */
    mock_reset();
    press_kana(k_d, 10, 100); press_kana(k_k, 11, 115); release_char(11, 140); release_char(10, 150);
    press_kana(k_k, 11, 200); press_kana(k_s, 12, 215); release_char(12, 240); release_char(11, 250);
    press_kana(k_d, 10, 300); press_kana(k_l, 13, 315); release_char(13, 340); release_char(10, 350);
    press_kana(k_l, 13, 400); press_kana(k_s, 12, 415); release_char(12, 440); release_char(13, 450);
    expect_romaji("reziosa");

    /* 2. Yōon (I+V -> きゃ, O+C -> じゃ) and numrow (L+5 -> ゎ, D+8 -> [) */
    mock_reset();
    press_kana(k_v, 20, 500); press_kana(k_i, 21, 515); release_char(21, 540); release_char(20, 550);
    press_kana(k_o, 22, 600); press_kana(k_c, 23, 615); release_char(23, 640); release_char(22, 650);
    press_kana(k_l, 13, 700); press_kana(k_5, 24, 715); release_char(24, 740); release_char(13, 750);
    press_kana(k_d, 10, 800); press_kana(k_8, 25, 815); release_char(25, 840); release_char(10, 850);
    int lbkt_off = expect_romaji_at(0, "kyazyaxwa");
    CHECK(mock_event_count == lbkt_off + 2 &&
              mock_event_log[lbkt_off].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[lbkt_off].value ==
                  ZMK_HID_USAGE(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_LEFT_BRACKET_AND_LEFT_BRACE) &&
              mock_event_log[lbkt_off + 1].kind == MOCK_EVT_KEYCODE_RELEASE,
          "D+8 emits '[' (KEY_LBKT)");

    /* 3. Non-combo key (6) commits promptly with timeout-ms=1 (no 100 ms Postfix wait) */
    mock_reset();
    press_kana(k_6, 26, 900);
    release_char(26, 910);
    CHECK(mock_event_count == 2 &&
              mock_event_log[0].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[0].value ==
                  ZMK_HID_USAGE(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_6_AND_CARET) &&
              mock_event_log[1].kind == MOCK_EVT_KEYCODE_RELEASE,
          "non-combo key 6 emits immediately on release with timeout-ms=1");

    /* 4. Crossing rollover (D↓ → K↓ → D↑ with short overlap=10ms) splits into か + い */
    mock_reset();
    press_kana(k_d, 10, 1000);
    press_kana(k_k, 11, 1040);
    release_char(10, 1050); /* overlap=10ms < min_overlap=20ms -> sequential */
    release_char(11, 1090);
    expect_romaji("kai");

    /* 5. Same layout switched to on-press emits immediately on 2nd press */
    chordis_engine_set_combo_commit_mode_for_test(CHORDIS_COMBO_COMMIT_ON_PRESS);
    mock_reset();
    press_kana(k_s, 12, 1200);
    press_kana(k_o, 22, 1220); /* S+O -> や immediately on press */
    expect_romaji("ya");
    release_char(22, 1250);
    release_char(12, 1260);
    expect_romaji("ya");

    TEST_END();
}

/* ── Timing trace tests (RSP_TRACE / CMD_TRACE_CTL) ──────── */

#define TRACE_TEST_CAP 64
static uint8_t trace_test_pkts[TRACE_TEST_CAP][CHORDIS_HOST_SYNC_REPORT_SIZE];
static struct chordis_sync_endpoint trace_test_eps[TRACE_TEST_CAP];
static size_t trace_test_count;

static void trace_test_capture_cb(struct chordis_sync_endpoint target,
                                  const uint8_t pkt[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    if (trace_test_count < TRACE_TEST_CAP) {
        trace_test_eps[trace_test_count] = target;
        memcpy(trace_test_pkts[trace_test_count], pkt, CHORDIS_HOST_SYNC_REPORT_SIZE);
        trace_test_count++;
    }
}

static void trace_test_clear(void) {
    trace_test_count = 0;
}

static uint16_t trace_u16_le(const uint8_t *pkt, size_t off) {
    return (uint16_t)pkt[off] | ((uint16_t)pkt[off + 1] << 8);
}

static void trace_send_ctl(struct chordis_sync_endpoint ep,
                           uint8_t ctl_flags, uint8_t cat_mask, uint8_t lease_sec,
                           int64_t ts, uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    req[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    req[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    req[2] = CHORDIS_HOST_SYNC_VERSION;
    req[3] = CHORDIS_SYNC_CMD_TRACE_CTL;
    req[4] = ctl_flags;
    req[5] = cat_mask;
    req[6] = lease_sec;
    chordis_host_sync_handle_packet(req, sizeof(req), ep, ts, rsp);
}

static void test_timing_trace_ctl_capability_lease_and_auto_stop(void) {
    TEST_BEGIN("timing-trace: CAP_TRACE, CMD_TRACE_CTL, lease, BYE/disconnect/TX-fail stop");
    mock_reset();
    chordis_engine_reset_test_state();
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    chordis_trace_register_tx_cb(trace_test_capture_cb);
    trace_test_clear();

    uint8_t req[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};

    /* QUERY reports CAP_TRACE and TRACE_ACTIVE=0 */
    sync_make_req(req, CHORDIS_SYNC_CMD_QUERY, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 0, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "QUERY returns ACK");
    CHECK((rsp[10] & CHORDIS_SYNC_FLAG2_CAP_TRACE) != 0, "ACK advertises CAP_TRACE");
    CHECK((rsp[10] & CHORDIS_SYNC_FLAG2_TRACE_ACTIVE) == 0, "TRACE_ACTIVE initially 0");

    /* Invalid args rejected */
    trace_send_ctl(chordis_sync_ep_usb(), 0x80, 0x07, 10, 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_ARG,
          "unknown ctl_flags bit rejected with ERR_BAD_ARG");
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0x80, 10, 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_ARG,
          "unknown cat_mask bit rejected with ERR_BAD_ARG");
    trace_send_ctl(chordis_sync_ep_ble(-1), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0x07, 10, 10, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ERR && rsp[5] == CHORDIS_SYNC_ERR_BAD_ARG,
          "unknown sender rejected with ERR_BAD_ARG");

    /* Enable with 5s lease: TRACE_ACTIVE=1 and helper_known stays false */
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0, 5, 100, rsp);
    CHECK(rsp[3] == CHORDIS_SYNC_RSP_ACK, "TRACE_CTL enable returns ACK");
    CHECK((rsp[10] & CHORDIS_SYNC_FLAG2_TRACE_ACTIVE) != 0, "TRACE_ACTIVE=1 after enable");
    CHECK(!chordis_host_sync_is_helper_known(chordis_sync_ep_usb()),
          "TRACE_CTL does not alter helper_known");

    /* Lease expiry auto-disables */
    mock_set_time(100);
    mock_advance_time(5000);
    CHECK(!chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB),
          "lease expiry disables trace");

    /* CMD_BYE auto-disables */
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0, 30, 6000, rsp);
    CHECK(chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB), "re-enabled for BYE test");
    sync_make_req(req, CHORDIS_SYNC_CMD_BYE, 0);
    chordis_host_sync_handle_packet(req, sizeof(req), chordis_sync_ep_usb(), 6010, rsp);
    CHECK(!chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB), "CMD_BYE disables trace");

    /* Disconnect auto-disables */
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0, 30, 6100, rsp);
    chordis_host_sync_on_disconnect(chordis_sync_ep_usb());
    CHECK(!chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB), "disconnect disables trace");

    /* Endpoint switch away auto-disables */
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0, 30, 6200, rsp);
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_ble(0), 6210);
    CHECK(!chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB), "endpoint switch disables trace");

    /* 8 consecutive TX failures auto-disable */
    chordis_host_sync_set_active_endpoint(chordis_sync_ep_usb(), 6300);
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE, 0, 30, 6310, rsp);
    for (int i = 0; i < 7; i++) {
        chordis_trace_on_tx_result(false);
    }
    CHECK(chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB), "7 failures keep trace active");
    chordis_trace_on_tx_result(false);
    CHECK(!chordis_trace_is_active_for_slot(CDIS_EP_SLOT_USB),
          "8th consecutive TX failure disables trace");

    chordis_trace_register_tx_cb(NULL);
    TEST_END();
}

static void test_timing_trace_combo_commit_rollover_gap_reject_and_3key(void) {
    TEST_BEGIN("timing-trace: combo commit, rollover, gap-reject, on-press, timeout");
    mock_reset();
    chordis_engine_reset_test_state();
    chordis_engine_set_combo_rollover_for_test(80, 1, 20);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    chordis_trace_register_tx_cb(trace_test_capture_cb);
    trace_test_clear();

    uint32_t k_hi[5] = {KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_yu[5] = {KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};

    /* When disabled: zero packets emitted */
    press_kana(k_hi, 10, 100);
    press_kana(k_yu, 11, 125);
    release_char(11, 150);
    release_char(10, 160);
    CHECK(trace_test_count == 0, "no trace packets emitted when disabled");

    /* Enable COMBO trace */
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE,
                   CHORDIS_SYNC_TRACE_CAT_COMBO, 60, 200, rsp);
    trace_test_clear();

    /* 1. Nested release combo commit (hi + yu -> hyu, gap=25ms) */
    press_kana(k_hi, 10, 300);
    press_kana(k_yu, 11, 325);
    release_char(11, 350);
    release_char(10, 360);
    CHECK(trace_test_count == 1, "nested combo emits 1 packet");
    CHECK(trace_test_pkts[0][3] == CHORDIS_SYNC_RSP_TRACE &&
              trace_test_pkts[0][4] == 0 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_COMBO_COMMIT &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_COMBO_NESTED_RELEASE &&
              trace_u16_le(trace_test_pkts[0], 8) == 25 &&
              trace_u16_le(trace_test_pkts[0], 12) == 80 &&
              trace_test_pkts[0][14] == 10 && trace_test_pkts[0][15] == 11 &&
              trace_test_pkts[0][16] == KANA_HI && trace_test_pkts[0][17] == KANA_YU &&
              trace_test_pkts[0][18] == KANA_HYU,
          "nested COMBO_COMMIT fields match");

    /* 2. Crossing release rollover (gap=40ms, overlap=10ms < min_overlap=20ms) */
    trace_test_clear();
    press_kana(k_hi, 10, 500);
    press_kana(k_yu, 11, 540);
    release_char(10, 550);
    release_char(11, 590);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_COMBO_ROLLOVER &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_ROLLOVER_MIN_OVERLAP &&
              trace_u16_le(trace_test_pkts[0], 8) == 40 &&
              trace_u16_le(trace_test_pkts[0], 10) == 10 &&
              trace_u16_le(trace_test_pkts[0], 12) == 20 &&
              trace_test_pkts[0][18] == KANA_HYU,
          "crossing rollover emits COMBO_ROLLOVER(MIN_OVERLAP)");

    /* 3. Gap exceeded (gap=95ms > combo_max_gap_ms=80ms) */
    trace_test_clear();
    press_kana(k_hi, 10, 700);
    press_kana(k_yu, 11, 795);
    release_char(10, 820);
    release_char(11, 830);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_COMBO_GAP_REJECT &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP &&
              trace_u16_le(trace_test_pkts[0], 8) == 95 &&
              trace_u16_le(trace_test_pkts[0], 12) == 80 &&
              trace_test_pkts[0][18] == KANA_HYU,
          "gap > combo_max_gap_ms emits COMBO_GAP_REJECT");

    /* 4. Combo timeout while held */
    trace_test_clear();
    press_kana(k_hi, 10, 1000);
    mock_advance_time(300);
    release_char(10, 1350);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_COMBO_TIMEOUT &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_TIMEOUT_STILL_HELD &&
              trace_u16_le(trace_test_pkts[0], 8) == 300,
          "combo timeout emits COMBO_TIMEOUT");

    chordis_trace_reset();
    chordis_trace_register_tx_cb(NULL);
    TEST_END();
}

static void test_timing_trace_thumb_postfix_miss_seq_and_3key(void) {
    TEST_BEGIN("timing-trace: thumb postfix commit/miss, 5.4 seq, 5.3/5.6 3-key");
    mock_reset();
    chordis_engine_reset_test_state();
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    chordis_trace_register_tx_cb(trace_test_capture_cb);

    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE,
                   CHORDIS_SYNC_TRACE_CAT_THUMB, 60, 0, rsp);
    trace_test_clear();

    uint32_t k_ka[5] = {KANA_KA, KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_sa[5] = {KANA_SA, KANA_ZA, KANA_NONE, KANA_NONE, KANA_NONE};

    /* 1. Postfix commit on thumb release (gap=40ms <= 100ms) */
    press_kana(k_ka, 1, 100);
    press_thumb(CHORDIS_SHIFT_0, 20, 140);
    release_thumb(CHORDIS_SHIFT_0, 20, 180);
    release_char(1, 190);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_THUMB_POSTFIX &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_POSTFIX_THUMB_UP &&
              trace_u16_le(trace_test_pkts[0], 8) == 40 &&
              trace_u16_le(trace_test_pkts[0], 12) == 100 &&
              trace_test_pkts[0][16] == KANA_KA &&
              trace_test_pkts[0][17] == CHORDIS_TRACE_KANA_SHIFT_BASE &&
              trace_test_pkts[0][18] == KANA_GA,
          "postfix thumb commit emits THUMB_POSTFIX");

    /* 2. 5.4 sequential rollover (t1=60ms, t2=10ms < min_overlap=20ms) */
    trace_test_clear();
    press_kana(k_ka, 1, 300);
    press_thumb(CHORDIS_SHIFT_0, 20, 360);
    release_char(1, 370);
    release_thumb(CHORDIS_SHIFT_0, 20, 410);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_THUMB_SEQ_CHECK &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_SEQ_MIN_OVERLAP &&
              trace_u16_le(trace_test_pkts[0], 8) == 60 &&
              trace_u16_le(trace_test_pkts[0], 10) == 10 &&
              trace_u16_le(trace_test_pkts[0], 12) == 20,
          "5.4 sequential rollover emits THUMB_SEQ_CHECK(MIN_OVERLAP)");

    /* 3. 5.3 char-thumb-char comparison (d1=30 <= d2=50) */
    trace_test_clear();
    press_kana(k_ka, 1, 600);
    press_thumb(CHORDIS_SHIFT_0, 20, 630);
    press_kana(k_sa, 2, 680);
    release_char(1, 700);
    release_thumb(CHORDIS_SHIFT_0, 20, 710);
    release_char(2, 720);
    mock_advance_time(120);
    CHECK(trace_test_count == 2 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_THUMB_3KEY_CMP &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_THUMB_CMP_FIRST &&
              trace_u16_le(trace_test_pkts[0], 8) == 30 &&
              trace_u16_le(trace_test_pkts[0], 10) == 50 &&
              trace_test_pkts[1][5] == CHORDIS_TRACE_KIND_THUMB_POSTFIX &&
              (trace_test_pkts[1][6] & 0x0F) == CHORDIS_TRACE_POSTFIX_CHAR_D1,
          "5.3 d1<=d2 emits THUMB_3KEY_CMP(FIRST) and THUMB_POSTFIX(CHAR_D1)");

    /* 4. Oneshot 5.4 Process D symmetric sequential check */
    chordis_engine_set_thumb_shift_mode_for_test(CHORDIS_THUMB_SHIFT_ONESHOT);
    trace_test_clear();
    press_thumb(CHORDIS_SHIFT_0, 20, 1000);
    press_kana(k_ka, 1, 1060);
    release_thumb(CHORDIS_SHIFT_0, 20, 1070); /* t1=60, t2=10 < 20 -> SEQ */
    release_char(1, 1110);
    mock_advance_time(120);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_THUMB_SEQ_CHECK &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_SEQ_MIN_OVERLAP &&
              (trace_test_pkts[0][6] & CHORDIS_TRACE_FLAG_BIT0) != 0 &&
              (trace_test_pkts[0][6] & CHORDIS_TRACE_FLAG_BIT1) != 0 &&
              trace_u16_le(trace_test_pkts[0], 8) == 60 &&
              trace_u16_le(trace_test_pkts[0], 10) == 10,
          "oneshot Process D emits THUMB_SEQ_CHECK with prefix+oneshot flags");

    chordis_trace_reset();
    chordis_trace_register_tx_cb(NULL);
    TEST_END();
}

static void test_timing_trace_ht_quick_tap_prior_idle_grace_and_hold(void) {
    TEST_BEGIN("timing-trace: HT prior-idle, quick-tap, tapping-term HOLD, and grace");
    mock_reset();
    chordis_engine_reset_test_state();
    chordis_engine_set_globals(200, 150, 30);
    chordis_engine_set_require_prior_idle_global(100);
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    chordis_trace_register_tx_cb(trace_test_capture_cb);

    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    trace_send_ctl(chordis_sync_ep_usb(), CHORDIS_SYNC_TRACE_CTL_ENABLE,
                   CHORDIS_SYNC_TRACE_CAT_HT, 60, 0, rsp);
    trace_test_clear();

    uint32_t k_ka[5] = {KANA_KA, KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_hi[5] = {KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_yu[5] = {KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};
    struct chordis_hold_config h_mod = {
        .binding = {.behavior_dev = "kp", .param1 = 0xE0},
        .flavor = CHORDIS_HT_FLAVOR_BALANCED,
    };

    /* 1. Tapping-term HOLD (no prior tap -> holds at 200ms) */
    press_kana_ht(k_ka, 10, 500, &h_mod);
    mock_advance_time(200);
    release_char(10, 750);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_HT_RESOLVE &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_HT_HOLD_TIMER &&
              trace_u16_le(trace_test_pkts[0], 8) == 200 &&
              trace_u16_le(trace_test_pkts[0], 12) == 200 &&
              trace_test_pkts[0][14] == 10 &&
              trace_test_pkts[0][18] == CHORDIS_TRACE_KANA_BINDING,
          "HT tapping-term emits HT_RESOLVE(HOLD_TIMER)");

    /* 2. Prior-idle suppression (plain tap at 1000, HT at 1050 < 100ms) */
    trace_test_clear();
    press_kana(k_hi, 1, 1000);
    release_char(1, 1020);
    press_kana_ht(k_ka, 10, 1050, &h_mod);
    release_char(10, 1080);
    mock_advance_time(200);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_HT_RESOLVE &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_HT_TAP_PRIOR_IDLE &&
              trace_u16_le(trace_test_pkts[0], 8) == 50 &&
              trace_u16_le(trace_test_pkts[0], 12) == 100,
          "prior-idle emits HT_RESOLVE(TAP_PRIOR_IDLE)");

    /* 3. Quick-tap suppression (same pos 10 at 1050 then 1180 -> 130ms >= prior_idle 100, < quick_tap 150) */
    trace_test_clear();
    press_kana_ht(k_ka, 10, 1180, &h_mod);
    release_char(10, 1210);
    mock_advance_time(200);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_HT_RESOLVE &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_HT_TAP_QUICK_TAP &&
              trace_u16_le(trace_test_pkts[0], 8) == 130 &&
              trace_u16_le(trace_test_pkts[0], 12) == 150,
          "quick-tap emits HT_RESOLVE(TAP_QUICK_TAP)");

    /* 4. Prior plain + later HT combo grace: rescued TAP (released 15ms after partner) */
    chordis_engine_set_require_prior_idle_global(0);
    trace_test_clear();
    press_kana(k_hi, 1, 2000);
    press_kana_ht(k_yu, 2, 2010, &h_mod);
    release_char(1, 2040); /* simultaneous (t1=10, overlap=30) -> arms 30ms grace */
    release_char(2, 2055); /* 15ms after partner release -> rescued TAP */
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_HT_RESOLVE &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_HT_TAP_GRACE_RESCUED &&
              trace_u16_le(trace_test_pkts[0], 10) == 15 &&
              trace_u16_le(trace_test_pkts[0], 12) == 30,
          "prior-plain HT grace rescue emits HT_RESOLVE(TAP_GRACE_RESCUED)");

    /* 5. Prior plain + later HT combo grace: expired HOLD */
    trace_test_clear();
    press_kana(k_hi, 1, 3000);
    press_kana_ht(k_yu, 2, 3010, &h_mod);
    release_char(1, 3040);
    mock_advance_time(30);
    release_char(2, 3100);
    CHECK(trace_test_count == 1 &&
              trace_test_pkts[0][5] == CHORDIS_TRACE_KIND_HT_RESOLVE &&
              (trace_test_pkts[0][6] & 0x0F) == CHORDIS_TRACE_HT_HOLD_GRACE_EXPIRED &&
              trace_u16_le(trace_test_pkts[0], 10) == 30 &&
              trace_u16_le(trace_test_pkts[0], 12) == 30,
          "prior-plain HT grace expiry emits HT_RESOLVE(HOLD_GRACE_EXPIRED)");

    chordis_trace_reset();
    chordis_trace_register_tx_cb(NULL);
    TEST_END();
}

static void test_timing_trace_anonymize_and_category_filter(void) {
    TEST_BEGIN("timing-trace: anonymize masks pos/kana and category filter isolates streams");
    mock_reset();
    chordis_engine_reset_test_state();
    chordis_host_sync_init();
    chordis_host_sync_set_initial_endpoint(chordis_sync_ep_usb());
    chordis_trace_register_tx_cb(trace_test_capture_cb);

    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE] = {0};
    trace_send_ctl(chordis_sync_ep_usb(),
                   CHORDIS_SYNC_TRACE_CTL_ENABLE | CHORDIS_SYNC_TRACE_CTL_ANONYMIZE,
                   CHORDIS_SYNC_TRACE_CAT_COMBO, 60, 0, rsp);
    trace_test_clear();

    uint32_t k_ka[5] = {KANA_KA, KANA_GA, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_hi[5] = {KANA_HI, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};
    uint32_t k_yu[5] = {KANA_YU, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE};

    /* Thumb postfix is filtered out when only CAT_COMBO is enabled */
    press_kana(k_ka, 1, 100);
    press_thumb(CHORDIS_SHIFT_0, 20, 130);
    release_thumb(CHORDIS_SHIFT_0, 20, 160);
    release_char(1, 170);
    CHECK(trace_test_count == 0, "CAT_THUMB filtered out when only CAT_COMBO enabled");

    /* Combo commit emitted with ANON flag and masked pos/kana */
    press_kana(k_hi, 10, 300);
    press_kana(k_yu, 11, 320);
    release_char(11, 340);
    release_char(10, 350);
    CHECK(trace_test_count == 1 &&
              (trace_test_pkts[0][6] & CHORDIS_TRACE_FLAG_ANON) != 0 &&
              trace_u16_le(trace_test_pkts[0], 8) == 20 &&
              trace_test_pkts[0][14] == CHORDIS_TRACE_POS_NA &&
              trace_test_pkts[0][15] == CHORDIS_TRACE_POS_NA &&
              trace_test_pkts[0][16] == CHORDIS_TRACE_KANA_NONE &&
              trace_test_pkts[0][17] == CHORDIS_TRACE_KANA_NONE &&
              trace_test_pkts[0][18] == CHORDIS_TRACE_KANA_NONE,
          "ANONYMIZE masks pos and kana while preserving timing values");

    chordis_trace_reset();
    chordis_trace_register_tx_cb(NULL);
    TEST_END();
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "-v") == 0) {
        mock_verbose = 1;
    }

    chordis_engine_init();

    if (argc > 1 && strcmp(argv[1], "--tracker-overflow") == 0) {
        test_tracker_exhaustion_recovers();
        test_thumb_tracker_exhaustion_recovers();
        test_suppressed_thumb_releases_cannot_evict_tracked_off();
        fprintf(stderr, "\n%d run, %d failed\n", tests_run, tests_failed);
        return tests_failed ? 1 : 0;
    }

    register_test_combos();

    test_passthrough_state_reference_count();
    test_passthrough_word_defaults();
    test_single_char_unshifted();
    test_char_release_before_timeout();
    test_char_thumb_timeout();
    test_thumb_tap_alone();
    test_thumb_held_then_char();
    test_spec_542_partition_d1_le_d2();
    test_spec_542_partition_d1_gt_d2();
    test_flush_char_wait();
    test_flush_thumb_held_unused();
    test_thumb_release_after_use();
    test_non_active_thumb_release_preserves_active_thumb();
    test_overlap_promote_newest_on_active_release();
    test_overlap_same_side_positions_are_independent();
    test_overlap_tap_on_last_release();
    test_overlap_promotion_inherits_used_state();
    test_buffered_char_thumb_wait_stable_across_promotion();
    test_buffered_char_thumb_wait_release_active_with_replacement();
    test_char_thumb_wait_d1_le_d2_clears_buffered();
    test_watchdog_expires_stale_held_thumbs();
    test_stale_watchdog_does_not_expire_new_thumb_episode();
    test_spec_552_sequential_short_overlap();
    test_char_combo_basic();
    test_pending_combo_wholly_inside_postfix_window();
    test_pending_combo_partially_inside_postfix_window();
    test_pending_combo_wholly_outside_postfix_window();
    test_combo_candidate_alone();
    test_combo_candidate_timeout_while_held();
    test_shifted_combo_candidate_timeout_while_held();
    test_combo_no_match();
    test_postfix_thumb_selects_newest_tracker_and_keeps_identity();
    test_postfix_timeout_uses_captured_newest_tracker();
    test_thumb_char_wait_ignores_unrelated_ht_release();
    test_held_thumb_remains_logically_active_after_char_timeout();
    test_holdtap_tap();
    test_holdtap_hold();
    test_holdtap_combo_candidate_hold();
    test_holdtap_combo_window_expires_independently();
    test_holdtap_combo_partner_ht_first();
    test_holdtap_multi_mod_both_tap();
    test_holdtap_multi_mod_combo_pair_identity();
    test_holdtap_press_failure_recovers();
    test_holdtap_globals_inherit_tapping_term();
    test_holdtap_globals_fallback_tapping_term_200();
    test_holdtap_globals_per_key_overrides();
    test_holdtap_globals_inherit_quick_tap();
    test_holdtap_prior_idle_gap_satisfied();
    test_holdtap_prior_idle_gap_violated();
    test_holdtap_prior_idle_same_key_release_counts();
    test_holdtap_prior_idle_per_key_overrides();
    test_holdtap_prior_idle_inherits_global();
    test_holdtap_chain_combo_with_ht();
    test_holdtap_thumb_within_timeout();
    test_holdtap_thumb_after_timeout();
    test_holdtap_quick_tap_repeat();
    test_holdtap_quick_tap_window_expired();
    test_holdtap_prior_plain_blocks_lone_hold();
    test_holdtap_prior_plain_clears_before_tapping_term();
    test_holdtap_prior_plain_clears_after_tapping_term();
    test_holdtap_prior_plain_does_not_break_combo();
    test_holdtap_prior_ht_does_not_block_lone_hold();
    test_holdtap_prior_hold_does_not_block_new_hold();
    test_holdtap_prior_combo_marker_key_release_unblocks_hold();
    test_holdtap_positional_lone_hold();
    test_holdtap_flush_releases_hold();
    test_flush_cancels_reused_tracker_timer();
    test_stale_timeout_does_not_resolve_new_interaction();
    test_combo_deadline_is_per_tracker();
    test_late_event_cannot_extend_combo_deadline();
    test_equal_timestamp_tracker_order_uses_position();
    test_quick_tap_last_tapped_requires_same_position();
    test_flush_failure_does_not_emit_under_stuck_hold();
    test_holdtap_hold_invisible_to_combo_iter();
    test_combo_uses_newest_matching_tracker();
    test_prior_plain_later_ht_tap_forms_combo();
    test_prior_plain_later_ht_hold_commits_prior_first();
    test_thumb_claim_cancels_short_hold_timer();
    test_flush_pending_combo_preserves_sidecar();
    test_combo_thumb_does_not_strand_ht_sidecar();
    test_external_binding_boundary_commits_pending_kana();
    test_hold_release_failure_retries_without_losing_state();
    test_holdtap_shorter_later_term_preserves_prior_ht();
    test_queued_hold_uses_absolute_deadline();
    test_late_release_cannot_beat_undispatched_tapping_term();
    test_pending_binding_release_defers_physical_off_output();
    test_queued_hold_commit_uses_absolute_deadline();
    test_thumb_tap_release_failure_is_retried();

    /* Kogaki (小書き) combos */
    test_kogaki_combo_basic();
    test_kogaki_combo_vowel();
    test_kogaki_combo_tu();
    test_kogaki_alone_silent();
    test_kogaki_no_match();
    test_kogaki_reverse_order();

    /* CDIS_KEY (raw keycode in kana slot) */
    test_cis_key_single_unshifted();
    test_cis_key_shifted_face();
    test_cis_key_kana_face_unaffected();
    test_cis_key_left_arrow();
    test_cis_key_with_modifier();
    test_cis_key_none_still_silent();
    test_cis_key_release_before_timeout();

    /* Host IME Sync (S2 unidirectional protocol & engine hooks) */
    test_host_sync_query_is_read_only();
    test_host_sync_rejects_bad_packets();
    test_host_sync_ime_on_off_no_keycode();
    test_host_sync_off_cancels_pending_kana_and_thumb();
    test_host_sync_off_deferred_during_mod_and_cancelled_by_on();
    test_host_sync_off_sync_complete_on_press_prevents_race();
    test_host_sync_off_deferred_during_builtin_hold_tap();
    test_host_sync_off_deferred_during_release_retry();
    test_host_sync_auto_off_priority_over_host_sync();
    test_host_sync_pt_word_coordination();
    test_host_sync_multi_host_and_disconnect();
    test_host_sync_unknown_sender_ignored();
    test_host_sync_local_toggle_updates_slot_and_clears_pending_off();
    test_host_sync_suppress_layer_separates_ime_and_layer();
    test_host_sync_default_layer_auto_off_emits_lang2_only();
    test_host_sync_standalone_layerless_mode();
    test_host_sync_multi_host_preserves_suppress_per_slot();
    test_host_sync_multi_source_layer_mapping();
    test_state_event_helper_known_deferred_endpoint_and_pack_flags();
    test_host_sync_v3_rejects_v2_packets();
    test_host_sync_v4_dynamic_profiles_labels_and_evt();
    test_host_sync_v3_per_endpoint_profiles_and_defaults();
    test_host_sync_v3_probe_local_src_reply_and_timeout();
    test_host_sync_v3_probe_local_layer_preserves_user_choice();
    test_host_sync_v3_probe_endpoint_switch_resync_and_timeout();

    /* Regression tests for B-1..B-7 */
    test_prefix_thumb_char_wait_suppresses_hold_tap();
    test_two_ht_combo_pending_one_promotes_to_hold();
    test_plain_combo_pair_not_hijacked_by_sidecar_ht();
    test_postfix_thumb_combo_split_commits_earlier_ht_standalone();
    test_tapping_term_with_held_thumb_returns_to_thumb_held();
    test_rapid_same_position_repress_no_duplicate_tracker();
    test_combo_timeout_shorter_than_timeout_ms_commits_standalone();
    test_host_sync_rejects_oversized_packet();
    test_host_sync_auto_off_deactivates_layer_activated_before_release();
    test_potential_chain_index_both_directions();
    test_release_retry_supports_duplicate_position_slots();
    test_auto_off_custom_and_disabled_ime_keycode();
    test_release_retry_abandons_after_max_attempts();
    test_hold_release_retry_abandons_after_max_attempts();
    test_char_thumb_wait_d1_gt_d2_buffers_combo_candidate();
    test_extended_kana_portable_romaji_and_silent_markers();
    test_cross_hand_dakuten_markers();
    test_shifted_combo_prefers_both_shifted_faces();
    test_combo_match_modes();
    test_combo_crossing_rollover_and_max_gap();
    test_chain_failure_fallback_and_d1_d2_partition();
    test_direct_triple_combo_all_orders_and_no_2key_output();
    test_direct_triple_combo_match_modes_and_shifted();
    test_naginata_v18_preset_and_gairaion();

    /* Thumb shift modes: oneshot (NICOLA-conformant) & continuous 5.7 */
    test_oneshot_prefix_s5_and_no_continuous_shift();
    test_oneshot_s5_second_char_and_timeout();
    test_oneshot_process_b_repartition_and_tiebreak();
    test_oneshot_slow_prefix_protected_from_process_b_and_d();
    test_oneshot_process_d_sequential_and_postfix_chain();
    test_oneshot_postfix_consumes_thumb_and_d1_gt_d2_enters_s5();
    test_oneshot_multi_thumb_rollover();
    test_continuous_space_before_shifted_char_order();

    /* Multi-layout & combo-set scope isolation */
    test_multi_layout_nicola_vs_naginata_and_combo_isolation();
    test_multi_layout_shared_combo_set_and_match_mode();
    test_multi_layout_zmk_layer_switch_auto_flush_and_fallback();
    test_multi_layout_per_layout_hold_tap_defaults();
    test_combo_set_priority_override_cancel_and_cache();
    test_combo_commit_on_press_and_safety_guards();
    test_shingeta_preset_chords_and_rollover();

    /* Timing trace telemetry (CMD_TRACE_CTL / RSP_TRACE) */
    test_timing_trace_ctl_capability_lease_and_auto_stop();
    test_timing_trace_combo_commit_rollover_gap_reject_and_3key();
    test_timing_trace_thumb_postfix_miss_seq_and_3key();
    test_timing_trace_ht_quick_tap_prior_idle_grace_and_hold();
    test_timing_trace_anonymize_and_category_filter();

    fprintf(stderr, "\n%d run, %d failed\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
