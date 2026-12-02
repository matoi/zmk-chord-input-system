/*
 * Host test runner for Chordis behavior adapters, DT-wired listeners, and
 * external passthrough provider ABI.
 *
 * Compiles and links the real production C files:
 *   - behaviors/behavior_cdis.c
 *   - behaviors/behavior_cdis_kana.c
 *   - behaviors/behavior_cdis_thumb.c
 *   - behaviors/behavior_cdis_source.c
 *   - behaviors/behavior_cdis_passthrough.c
 *   - behaviors/behavior_cdis_passthrough_hold.c
 *   - behaviors/behavior_cdis_passthrough_word.c
 *   - behaviors/chordis_engine.c (with auto-off & position listeners enabled)
 *   - behaviors/chordis_host_sync.c
 *   - behaviors/chordis_passthrough_state.c (with external provider ABI enabled)
 *   - behaviors/chordis_release_retry.c
 *   - behaviors/chordis_sources.c
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mock_runtime.h"

#include <drivers/behavior.h>
#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <zmk/behavior.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/keys.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>

#define CHORDIS_TEST_LAYER 2
#define CHORDIS_TEST_LAYER_ALT 3

static int         tests_run      = 0;
static int         tests_failed   = 0;
static const char *current_test   = NULL;
static bool        current_failed = false;

static int     local_source_cb_count = 0;
static uint8_t local_source_last     = CHORDIS_SOURCE_UNMAPPED;

static void on_local_source_change(uint8_t source_id) {
    local_source_cb_count++;
    local_source_last = source_id;
}

static int invoke_behavior(const char *dev_name, uint32_t param1,
                           uint32_t pos, uint32_t layer, int64_t ts,
                           bool pressed) {
    const struct device *dev = zmk_behavior_get_binding(dev_name);
    if (dev == NULL || dev->api == NULL) {
        fprintf(stderr, "invoke_behavior: missing device '%s'\n", dev_name);
        return -ENODEV;
    }
    const struct behavior_driver_api *api =
        (const struct behavior_driver_api *)dev->api;
    struct zmk_behavior_binding binding = {
        .behavior_dev = dev_name,
        .param1 = param1,
        .param2 = 0,
    };
    struct zmk_behavior_binding_event ev = {
        .layer = layer,
        .position = pos,
        .timestamp = ts,
    };
    mock_set_time(ts);
    return pressed ? api->binding_pressed(&binding, ev)
                   : api->binding_released(&binding, ev);
}

static void reset_all(void) {
    mock_binding_press_error = 0;
    mock_binding_release_error = 0;
    mock_set_downstream_position_listener(NULL);
    mock_e2e_behavior_effects = false;
    chordis_engine_flush(0);
    struct zmk_behavior_binding_event ev = { .position = 0, .timestamp = 0 };
    chordis_on_thumb_released(CHORDIS_SHIFT_0, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_1, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_2, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_3, ev);
    chordis_engine_set_globals(200, 0, 30);
    chordis_engine_set_ht_defaults(CHORDIS_HT_FLAVOR_BALANCED, false);
    chordis_engine_set_require_prior_idle_global(0);
    chordis_engine_reset_test_state();
    chordis_clear_active_layer();
    chordis_set_current_source_id(0);
    chordis_host_sync_init();
    chordis_engine_set_sync_state(false, false);
    chordis_pt_word_deactivate_silent();
    chordis_pt_binding_clear_all();
    chordis_register_local_source_change_cb(on_local_source_change);
    local_source_cb_count = 0;
    local_source_last = CHORDIS_SOURCE_UNMAPPED;
    mock_reset();
}

#define TEST_BEGIN(name) do {                                  \
    current_test = (name);                                     \
    current_failed = false;                                    \
    tests_run++;                                               \
    reset_all();                                               \
} while (0)

#define TEST_END() do {                                        \
    if (!current_failed) fprintf(stderr, "PASS: %s\n", current_test); \
} while (0)

#define FAIL(fmt, ...) do {                                    \
    fprintf(stderr, "FAIL: %s — " fmt "\n", current_test, ##__VA_ARGS__); \
    mock_dump_log();                                           \
    tests_failed++;                                            \
    current_failed = true;                                     \
    return;                                                    \
} while (0)

#define CHECK(cond, fmt, ...) do {                             \
    if (!(cond)) FAIL(fmt, ##__VA_ARGS__);                     \
} while (0)

static uint32_t ascii_to_encoded(char c) {
    if (c >= 'a' && c <= 'z') {
        return ZMK_HID_USAGE(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_A + (c - 'a'));
    }
    return 0;
}

static void expect_romaji_at(int offset, const char *romaji) {
    size_t len = strlen(romaji);
    CHECK(offset + (int)(len * 2) <= mock_event_count,
          "expected romaji \"%s\" at offset %d (count=%d)",
          romaji, offset, mock_event_count);
    for (size_t i = 0; i < len; i++) {
        uint32_t enc = ascii_to_encoded(romaji[i]);
        int p = offset + (int)(i * 2);
        int r = p + 1;
        CHECK(mock_event_log[p].kind == MOCK_EVT_KEYCODE_PRESS &&
              mock_event_log[p].value == enc &&
              mock_event_log[r].kind == MOCK_EVT_KEYCODE_RELEASE &&
              mock_event_log[r].value == enc,
              "romaji mismatch for '%c' at idx %d", romaji[i], p);
    }
}

static void expect_keycode_tap_at(int offset, uint32_t encoded, const char *label) {
    CHECK(offset + 2 <= mock_event_count,
          "expected keycode tap %s at offset %d (count=%d)",
          label, offset, mock_event_count);
    CHECK(mock_event_log[offset].kind == MOCK_EVT_KEYCODE_PRESS &&
          mock_event_log[offset].value == encoded &&
          mock_event_log[offset + 1].kind == MOCK_EVT_KEYCODE_RELEASE &&
          mock_event_log[offset + 1].value == encoded,
          "keycode tap mismatch for %s at idx %d", label, offset);
}

static void expect_binding_at(int idx, enum mock_event_kind kind,
                              const char *dev, uint32_t param1, uint32_t layer) {
    CHECK(idx < mock_event_count,
          "expected binding %s at idx %d (count=%d)", dev, idx, mock_event_count);
    CHECK(mock_event_log[idx].kind == kind &&
          mock_event_log[idx].behavior_dev != NULL &&
          strcmp(mock_event_log[idx].behavior_dev, dev) == 0 &&
          mock_event_log[idx].value == param1 &&
          mock_event_log[idx].layer == layer,
          "binding mismatch at idx %d: got kind=%s dev=%s val=0x%x layer=%u",
          idx, mock_event_kind_name(mock_event_log[idx].kind),
          mock_event_log[idx].behavior_dev ? mock_event_log[idx].behavior_dev : "(null)",
          mock_event_log[idx].value, mock_event_log[idx].layer);
}

/* ── 1. behavior_cdis.c: normal char + hold-tap ───────────── */
static void test_cdis_char_normal_and_ht(void) {
    TEST_BEGIN("adapter cdis: normal char, DT hold-tap, and hold-trigger-key-positions");

    /* Plain char key: press + release + 100ms timeout -> "ka" */
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "plain press");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 30, false) ==
          ZMK_BEHAVIOR_OPAQUE, "plain release");
    mock_advance_time(120);
    CHECK(mock_event_count == 4, "expected 4 events for ka, got %d", mock_event_count);
    expect_romaji_at(0, "ka");

    /* Hold-tap char key: DT tapping_term_ms = 180 -> hold &kp LSHFT */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 200, true) ==
          ZMK_BEHAVIOR_OPAQUE, "ht press");
    mock_advance_time(379);
    CHECK(mock_event_count == 0, "must not promote before 180ms");
    mock_advance_time(380);
    CHECK(mock_event_count == 1, "expected LSHFT press at 380ms");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LSHFT, CHORDIS_TEST_LAYER);
    CHECK(chordis_is_hold_active(), "hold must be active");

    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 400, false) ==
          ZMK_BEHAVIOR_OPAQUE, "ht release");
    CHECK(mock_event_count == 2, "expected LSHFT release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", LSHFT, CHORDIS_TEST_LAYER);
    CHECK(!chordis_is_hold_active(), "hold must clear after release");

    /* hold-trigger-key-positions = {20, 21}: pressing pos 5 (outside trigger set)
     * while holding cdis_ht resolves both as kana tap without hold activation. */
    mock_event_count = 0;
    mock_set_keymap_binding(20, "kp", A);
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 500, true) ==
          ZMK_BEHAVIOR_OPAQUE, "ht press 2");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 520, true) ==
          ZMK_BEHAVIOR_OPAQUE, "non-trigger partner press");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 540, false) ==
          ZMK_BEHAVIOR_OPAQUE, "non-trigger partner release");
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 560, false) ==
          ZMK_BEHAVIOR_OPAQUE, "ht tap release");
    mock_advance_time(700);
    CHECK(mock_event_count == 8, "both should emit kana (sa + ka), got %d", mock_event_count);
    expect_romaji_at(0, "sa");
    expect_romaji_at(4, "ka");

    TEST_END();
}

/* ── 2. behavior_cdis.c: passthrough, errors, sync_off ────── */
static void test_cdis_char_passthrough_and_errors(void) {
    TEST_BEGIN("adapter cdis: modifier passthrough, error handling, sync_off");

    /* Modifier passthrough -> invokes base layer binding (layer 0) */
    mock_set_keymap_binding(5, "kp", A);
    mock_explicit_mods = MOD_LCTL;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt press");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", A, 0);

    /* Even if Ctrl is released before the char key, release still goes to base */
    mock_explicit_mods = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 30, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt release");
    CHECK(mock_event_count == 2, "expected press + release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", A, 0);

    /* Missing default-layer binding -> suppressed, release consumed */
    mock_event_count = 0;
    mock_explicit_mods = MOD_LCTL;
    CHECK(invoke_behavior("cdis_plain", 0, 6, CHORDIS_TEST_LAYER, 50, true) ==
          ZMK_BEHAVIOR_OPAQUE, "missing base press");
    CHECK(invoke_behavior("cdis_plain", 0, 6, CHORDIS_TEST_LAYER, 60, false) ==
          ZMK_BEHAVIOR_OPAQUE, "missing base release");
    CHECK(mock_event_count == 0, "missing base must emit nothing");

    /* Recursive default-layer binding -> suppressed */
    mock_set_keymap_binding(7, "cdis_plain", 0);
    CHECK(invoke_behavior("cdis_plain", 0, 7, CHORDIS_TEST_LAYER, 70, true) ==
          ZMK_BEHAVIOR_OPAQUE, "recursive base press");
    CHECK(invoke_behavior("cdis_plain", 0, 7, CHORDIS_TEST_LAYER, 80, false) ==
          ZMK_BEHAVIOR_OPAQUE, "recursive base release");
    CHECK(mock_event_count == 0, "recursive base must emit nothing");

    /* Base-layer press failure -> returns error and suppresses release */
    mock_binding_press_error = -EAGAIN;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 90, true) ==
          -EAGAIN, "press failure propagated");
    mock_binding_press_error = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 100, false) ==
          ZMK_BEHAVIOR_OPAQUE, "failed press release suppressed");
    CHECK(mock_event_count == 0, "failed press must emit nothing");

    /* Out-of-bounds position -> safe opaque return */
    CHECK(invoke_behavior("cdis_plain", 0, ZMK_KEYMAP_LEN, CHORDIS_TEST_LAYER, 110, true) ==
          ZMK_BEHAVIOR_OPAQUE, "oob press");
    CHECK(invoke_behavior("cdis_plain", 0, ZMK_KEYMAP_LEN, CHORDIS_TEST_LAYER, 120, false) ==
          ZMK_BEHAVIOR_OPAQUE, "oob release");

    /* sync_off_completed: armed deferred OFF completes synchronously and
     * dispatches the very first key press to the default layer. */
    mock_explicit_mods = 0;
    mock_active_layers_mask = 1u | (1u << CHORDIS_TEST_LAYER);
    chordis_set_active_layer(CHORDIS_TEST_LAYER);
    chordis_engine_arm_auto_off_for_test(CHORDIS_TEST_LAYER, 150);
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 160, true) ==
          ZMK_BEHAVIOR_OPAQUE, "sync_off press");
    CHECK(chordis_engine_get_active_layer() == -1, "layer deactivated synchronously");
    expect_keycode_tap_at(0, LANG2, "LANG2 from sync_off");
    expect_binding_at(2, MOCK_EVT_BINDING_PRESS, "kp", A, 0);
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 170, false) ==
          ZMK_BEHAVIOR_OPAQUE, "sync_off release");
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", A, 0);

    TEST_END();
}

/* ── 3. Shared active passthrough binding table capacity ──── */
static void test_cdis_pt_binding_table_capacity_and_reuse(void) {
    TEST_BEGIN("adapter P-2: active passthrough binding table capacity and reuse");

    mock_explicit_mods = MOD_LCTL;
    /* Default CONFIG_ZMK_CHORDIS_MAX_TRACKERS = 10 slots shared across adapters */
    for (uint32_t i = 0; i < 10; i++) {
        mock_set_keymap_binding((uint8_t)(10 + i), "kp", A + i);
    }
    mock_set_keymap_binding(20, "kp", C);

    /* Fill 8 via cdis_plain, 1 via cdis_thumb_l, 1 via cdis_pt_ctrl */
    for (uint32_t i = 0; i < 8; i++) {
        CHECK(invoke_behavior("cdis_plain", 0, 10 + i, CHORDIS_TEST_LAYER, 10 + i, true) ==
              ZMK_BEHAVIOR_OPAQUE, "fill char slot %u", i);
    }
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 18, CHORDIS_TEST_LAYER, 18, true) ==
          ZMK_BEHAVIOR_OPAQUE, "fill thumb slot");
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 19, CHORDIS_TEST_LAYER, 19, true) ==
          ZMK_BEHAVIOR_OPAQUE, "fill pt slot");
    CHECK(mock_event_count == 10, "expected 10 base presses, got %d", mock_event_count);

    /* 11th simultaneous passthrough key is safely suppressed without invoking base */
    CHECK(invoke_behavior("cdis_plain", 0, 20, CHORDIS_TEST_LAYER, 25, true) ==
          ZMK_BEHAVIOR_OPAQUE, "11th press suppressed");
    CHECK(mock_event_count == 10, "11th press must not invoke base binding");
    CHECK(invoke_behavior("cdis_plain", 0, 20, CHORDIS_TEST_LAYER, 26, false) ==
          ZMK_BEHAVIOR_OPAQUE, "11th release suppressed");
    CHECK(mock_event_count == 10, "11th release must not emit anything");

    /* Releasing one slot allows pos 20 to succeed */
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 18, CHORDIS_TEST_LAYER, 30, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release thumb slot");
    CHECK(mock_event_count == 11, "thumb base released");
    CHECK(invoke_behavior("cdis_plain", 0, 20, CHORDIS_TEST_LAYER, 35, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pos 20 now fits");
    CHECK(mock_event_count == 12, "pos 20 base pressed");
    expect_binding_at(11, MOCK_EVT_BINDING_PRESS, "kp", C, 0);

    /* Release remaining held keys cleanly */
    CHECK(invoke_behavior("cdis_plain", 0, 20, CHORDIS_TEST_LAYER, 40, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release pos 20");
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 19, CHORDIS_TEST_LAYER, 41, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release pos 19");
    for (uint32_t i = 0; i < 8; i++) {
        CHECK(invoke_behavior("cdis_plain", 0, 10 + i, CHORDIS_TEST_LAYER, 42 + i, false) ==
              ZMK_BEHAVIOR_OPAQUE, "release char slot %u", i);
    }
    CHECK(mock_event_count == 22, "all 11 pressed bindings released cleanly");

    TEST_END();
}

/* ── 4. behavior_cdis_thumb.c: tap, shift, S-1 passthrough ── */
static void test_cdis_thumb_normal_and_passthrough(void) {
    TEST_BEGIN("adapter thumb: tap, shift, and S-1 modifier passthrough");

    /* Normal thumb tap -> &kp SPACE */
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb press");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 40, false) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb release");
    CHECK(mock_event_count == 2, "expected thumb tap press+release");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", SPACE, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", SPACE, CHORDIS_TEST_LAYER);

    /* Prefix thumb + char -> shifted kana ("ga") */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "shift thumb press");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 110, true) ==
          ZMK_BEHAVIOR_OPAQUE, "char press under thumb");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 120, false) ==
          ZMK_BEHAVIOR_OPAQUE, "char release");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 130, false) ==
          ZMK_BEHAVIOR_OPAQUE, "shift thumb release");
    CHECK(mock_event_count == 4, "expected ga (4 keycode events), got %d", mock_event_count);
    expect_romaji_at(0, "ga");

    /* S-1: modifier held -> thumb passes through to default layer, NOT THUMB_HELD */
    mock_event_count = 0;
    mock_set_keymap_binding(30, "kp", SPACE);
    mock_explicit_mods = MOD_LCTL;
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 200, true) ==
          ZMK_BEHAVIOR_OPAQUE, "S-1 thumb pt press");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", SPACE, 0);

    /* Release Ctrl before releasing thumb -> still releases default layer */
    mock_explicit_mods = 0;
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 220, false) ==
          ZMK_BEHAVIOR_OPAQUE, "S-1 thumb pt release");
    CHECK(mock_event_count == 2, "expected base press + release only");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", SPACE, 0);

    /* Subsequent char must be unshifted ("ka"), proving engine never stuck in THUMB_HELD */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 250, true) ==
          ZMK_BEHAVIOR_OPAQUE, "char after S-1 press");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 260, false) ==
          ZMK_BEHAVIOR_OPAQUE, "char after S-1 release");
    mock_advance_time(360);
    expect_romaji_at(0, "ka");

    TEST_END();
}

/* ── 5. behavior_cdis_source.c: unified source switching & guards ── */
static void test_cdis_source_switch_and_guards(void) {
    TEST_BEGIN("adapter source: &cdis_src switching, dynamic pt_word restore, guards");

    /* DT sources loaded via SYS_INIT:
     *   0 -> layer 0, LANG2
     *   1 -> layer 2, LANG1
     *   2 -> layer 2, LC(LS(K))
     *   3 -> layer 3, keycode=0
     */
    CHECK(chordis_source_find(0) != NULL && chordis_source_find(3) != NULL,
          "DT sources must be registered via SYS_INIT");

    /* &cdis_src 1 -> activates layer 2, emits LANG1, notifies source_id=1 */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 press");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) != 0,
          "layer 2 active");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER,
          "engine active layer == 2");
    CHECK(chordis_get_current_source_id() == 1, "current source_id == 1");
    CHECK(local_source_cb_count == 1 && local_source_last == 1, "local source == 1");
    expect_keycode_tap_at(0, LANG1, "LANG1");

    /* &cdis_src 1 while pt_word active -> silently clears pt_word, single LANG1 */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word activate");
    CHECK(chordis_is_pt_word_active(), "pt_word active");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 1, 40, CHORDIS_TEST_LAYER, 30, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 while pt_word active");
    CHECK(!chordis_is_pt_word_active(), "pt_word silently cleared on cdis_src");
    CHECK(!chordis_is_passthrough_behavior_active(), "passthrough refcount cleared");
    CHECK(mock_event_count == 2, "only single LANG1 from cdis_src 1, got %d", mock_event_count);
    expect_keycode_tap_at(0, LANG1, "single LANG1");

    /* Buffer kana ("ka"), then &cdis_src 2 -> flushes "ka" BEFORE LC(LS(K)),
     * stays on layer 2, updates source_id to 2 */
    mock_event_count = 0;
    int act_before = mock_layer_activate_count;
    int deact_before = mock_layer_deactivate_count;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 50, true) ==
          ZMK_BEHAVIOR_OPAQUE, "buffer ka");
    CHECK(invoke_behavior("cdis_src", 2, 41, CHORDIS_TEST_LAYER, 60, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 2 press");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) != 0,
          "layer 2 remains active for source 2");
    CHECK(mock_layer_activate_count == act_before &&
          mock_layer_deactivate_count == deact_before,
          "same-layer switch must not flap layer");
    CHECK(chordis_get_current_source_id() == 2, "current source_id == 2");
    CHECK(local_source_last == 2, "local source == 2");
    CHECK(mock_event_count == 6, "expected ka (4) + LC(LS(K)) (2), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_keycode_tap_at(4, LC(LS(K)), "LC(LS(K)) after flush");

    /* Dynamic pt_word restore: activating unoverridden &cdis_pt_word while on
     * source 2 taps source 0's keycode (LANG2), and deactivating restores
     * source 2's keycode (LC(LS(K))) rather than hardcoded LANG1. */
    mock_dispatch_emitted_keycodes = true;
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 70, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word activate on source 2");
    CHECK(chordis_is_pt_word_active(), "pt_word active on source 2");
    expect_keycode_tap_at(0, LANG2, "LANG2 from source 0");
    mock_event_count = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 80);
    CHECK(!chordis_is_pt_word_active(), "SPACE deactivates pt_word");
    expect_keycode_tap_at(0, LC(LS(K)), "LC(LS(K)) restored for source 2");
    mock_dispatch_emitted_keycodes = false;

    /* &cdis_src 3 -> switches layer 2 -> layer 3, keycode=0 emits 0 keycodes */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 3, 43, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 3 press");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) == 0,
          "layer 2 deactivated");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER_ALT)) != 0,
          "layer 3 active");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "engine active layer == 3");
    CHECK(chordis_get_current_source_id() == 3, "current source_id == 3");
    CHECK(mock_event_count == 0, "source 3 (keycode=0) must emit 0 keycodes");

    /* &cdis_src 0 -> deactivates layer 3, emits LANG2, notifies source_id=0 */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 0, 44, CHORDIS_TEST_LAYER_ALT, 110, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 0 press");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER_ALT)) == 0,
          "layer 3 deactivated");
    CHECK(chordis_engine_get_active_layer() == -1, "engine active layer cleared");
    CHECK(chordis_get_current_source_id() == 0, "current source_id == 0");
    CHECK(local_source_last == 0, "local source == 0");
    CHECK(mock_event_count == 2, "expected LANG2 only, got %d", mock_event_count);
    expect_keycode_tap_at(0, LANG2, "LANG2 on source 0");

    /* &cdis_src 1 when layer_suppressed == true skips layer activation, still sends LANG1 */
    chordis_engine_set_sync_state(false, true);
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 120, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 suppressed");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) == 0,
          "layer must stay inactive while suppressed");
    CHECK(chordis_get_current_source_id() == 1, "source_id updated while suppressed");
    expect_keycode_tap_at(0, LANG1, "LANG1 while suppressed");

    /* &cdis_src blocked while binding release is pending (-EAGAIN, preserves pt_word) */
    chordis_engine_set_sync_state(false, false);
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 140, true) ==
          ZMK_BEHAVIOR_OPAQUE, "re-enable layer 2");
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 150, true) ==
          ZMK_BEHAVIOR_OPAQUE, "activate pt_word before retry");
    mock_binding_release_error = -EAGAIN;
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = A };
    struct zmk_behavior_binding_event ev = { .position = 9, .timestamp = 160 };
    CHECK(chordis_binding_release_or_defer(&stuck, ev) == -EAGAIN, "arm release retry");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 0, 44, CHORDIS_TEST_LAYER, 165, true) ==
          -EAGAIN, "cdis_src 0 deferred while release pending");
    CHECK(chordis_is_pt_word_active(), "pt_word preserved on EAGAIN");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) != 0,
          "layer preserved on EAGAIN");
    /* Let retry succeed so cleanup is clean */
    mock_binding_release_error = 0;
    mock_advance_time(180);
    CHECK(!chordis_binding_release_pending(), "retry cleared");

    /* &cdis_src 0 silently clears pt_word (no LANG1 before LANG2) */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 0, 44, CHORDIS_TEST_LAYER, 200, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 0 clears pt_word");
    CHECK(!chordis_is_pt_word_active(), "pt_word cleared");
    CHECK(mock_event_count == 2, "expected LANG2 only (no LANG1), got %d", mock_event_count);
    expect_keycode_tap_at(0, LANG2, "LANG2 only");

    /* Layer mutation failure must not emit LANG1 */
    mock_event_count = 0;
    mock_layer_activate_error = -EINVAL;
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 220, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 handles layer error");
    CHECK(mock_event_count == 0, "no LANG1 when layer activation fails");
    mock_layer_activate_error = 0;

    /* Unregistered or invalid source IDs are safe no-ops */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 99, 40, 0, 230, true) ==
          ZMK_BEHAVIOR_OPAQUE, "unregistered source_id");
    CHECK(invoke_behavior("cdis_src", 255, 40, 0, 235, true) ==
          ZMK_BEHAVIOR_OPAQUE, "unmapped source_id");
    CHECK(mock_event_count == 0, "invalid source_ids emit nothing");

    TEST_END();
}

/* ── 5b. Deferred layer-to-layer switch on char press ─────── */
static void test_cdis_deferred_layer_to_layer_switch(void) {
    TEST_BEGIN("adapter cdis: deferred layer 2 -> layer 3 switch (non-cdis and inline cdis)");

    /* Start on source 1 (layer 2) */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "switch to source 1");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER, "layer 2 active");

    /* Hold Ctrl and receive deferred layer switch to layer 3 */
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_sync_switch_layer(CHORDIS_TEST_LAYER_ALT, 20);
    CHECK(chordis_engine_is_pending_off(), "deferred transition armed");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER,
          "layer 2 still active while Ctrl held");

    /* Case A: layer 3 has non-chordis binding &kp C at pos 5 */
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER_ALT, 5, "kp", C);
    mock_explicit_mods = 0;
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 30, true) ==
          ZMK_BEHAVIOR_OPAQUE, "press triggers sync switch to layer 3 (&kp C)");
    CHECK(!chordis_engine_is_pending_off(), "deferred transition completed");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "layer 3 now active");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) == 0,
          "layer 2 deactivated");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER_ALT)) != 0,
          "layer 3 activated");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", C, CHORDIS_TEST_LAYER_ALT);
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 40, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release invokes layer 3 &kp C release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", C, CHORDIS_TEST_LAYER_ALT);

    /* Case B: switch back to layer 2, defer to layer 3 where pos 5 is cdis_ht
     * (inline chord char dispatch without passthrough recursion) */
    CHECK(invoke_behavior("cdis_src", 1, 40, CHORDIS_TEST_LAYER_ALT, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "back to source 1");
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER_ALT, 5, "cdis_ht", 0);
    mock_explicit_mods = MOD_LCTL;
    chordis_engine_sync_switch_layer(CHORDIS_TEST_LAYER_ALT, 110);
    CHECK(chordis_engine_is_pending_off(), "deferred transition armed 2");
    mock_explicit_mods = 0;
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 120, true) ==
          ZMK_BEHAVIOR_OPAQUE, "press triggers inline cdis_ht on layer 3");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "layer 3 active");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 140, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release inline cdis_ht");
    mock_advance_time(260);
    CHECK(mock_event_count == 4, "expected sa (4 events) from layer 3 cdis_ht, got %d",
          mock_event_count);
    expect_romaji_at(0, "sa");

    TEST_END();
}

/* ── 6. behavior_cdis_passthrough.c: normal + S-4 boundary ── */
static void test_cdis_passthrough_and_boundary_only(void) {
    TEST_BEGIN("adapter passthrough: commit-before-inner, fallback, and S-4 boundary-only");

    /* Normal wrapper commits pending kana BEFORE invoking inner &kp LCTRL */
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "buffer ka");
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_ctrl press");
    CHECK(mock_event_count == 5, "expected ka (4) + LCTRL press (1), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 30, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_ctrl release");
    expect_binding_at(5, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    /* Unmatched release (PT_NONE) must not invoke inner binding release */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 40, false) ==
          ZMK_BEHAVIOR_OPAQUE, "unmatched release");
    CHECK(mock_event_count == 0, "unmatched release must emit nothing");

    /* When passthrough is active (external provider active):
     *   - normal wrapper falls back to default layer
     *   - S-4 boundary-only wrapper still invokes inner &caps_word! */
    mock_set_keymap_binding(15, "kp", A);
    mock_set_keymap_binding(16, "kp", C);
    mock_ext_pt_provider_state.active = true;
    mock_event_count = 0;

    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 50, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_ctrl fallback press");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", A, 0);
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 60, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_ctrl fallback release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", A, 0);

    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 70, true) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only press while provider active");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "caps_word", 0, CHORDIS_TEST_LAYER);
    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 80, false) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "caps_word", 0, CHORDIS_TEST_LAYER);

    /* S-4 boundary-only + sync_off_completed: MUST fall back to default layer */
    mock_ext_pt_provider_state.active = false;
    mock_active_layers_mask = 1u | (1u << CHORDIS_TEST_LAYER);
    chordis_set_active_layer(CHORDIS_TEST_LAYER);
    chordis_engine_arm_auto_off_for_test(CHORDIS_TEST_LAYER, 90);
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only sync_off press");
    expect_keycode_tap_at(0, LANG2, "LANG2 from sync_off");
    expect_binding_at(2, MOCK_EVT_BINDING_PRESS, "kp", C, 0);
    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 110, false) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only sync_off release");
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", C, 0);

    TEST_END();
}

/* ── 7. behavior_cdis_passthrough_word.c: full lifecycle ──── */
static void test_cdis_passthrough_word_lifecycle_and_strict_mods(void) {
    TEST_BEGIN("adapter pt_word: commit-before-activate, continue-list, strict-mods, mutex");

    /* Enable real keycode listener dispatch on emitted keycodes so tapping
     * LANG2 during activation exercises the real ordering invariant. */
    mock_dispatch_emitted_keycodes = true;

    /* Buffer kana ("ka"), then activate &cdis_pt_word */
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "buffer ka");
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word activate");
    CHECK(chordis_is_pt_word_active(), "pt_word must remain active after LANG2 tap");
    CHECK(chordis_should_passthrough(), "passthrough active");
    CHECK(mock_event_count == 6, "expected ka (4) + LANG2 (2), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_keycode_tap_at(4, LANG2, "LANG2");

    /* Continuation keys: A, 1, LSHFT, MINUS, RShift+MINUS (UNDERSCORE), BSPC */
    mock_event_count = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_A, 0, true, 30);
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_1_AND_EXCLAMATION, 0, true, 35);
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_LEFTSHIFT, 0, true, 40);
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, 0, true, 45);
    mock_explicit_mods = MOD_RSFT;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, 0, true, 50);
    mock_explicit_mods = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_DELETE_BACKSPACE, 0, true, 55);
    CHECK(chordis_is_pt_word_active(), "all continuation keys must keep pt_word active");
    CHECK(mock_event_count == 0, "no LANG1 emitted during continuation");

    /* Non-continuation key (SPACE) deactivates and taps LANG1 */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 60);
    CHECK(!chordis_is_pt_word_active(), "SPACE must deactivate pt_word");
    CHECK(!chordis_should_passthrough(), "passthrough released");
    expect_keycode_tap_at(0, LANG1, "LANG1 on SPACE");

    /* Strict modifiers: plain A continues, Ctrl+A deactivates;
     * plain MINUS continues, RShift+MINUS continues, Ctrl+MINUS deactivates! */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "strict activate");
    CHECK(chordis_is_pt_word_active(), "strict active");
    mock_event_count = 0;

    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_A, 0, true, 110);
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, 0, true, 115);
    mock_explicit_mods = MOD_RSFT;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, 0, true, 120);
    CHECK(chordis_is_pt_word_active(), "RShift+MINUS matches UNDERSCORE in strict mode");

    /* Ctrl+MINUS must deactivate in strict mode (B-8 fix) */
    mock_explicit_mods = MOD_LCTL;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, 0, true, 125);
    CHECK(!chordis_is_pt_word_active(), "Ctrl+MINUS must deactivate strict pt_word");
    expect_keycode_tap_at(0, LANG1, "LANG1 on Ctrl+MINUS");
    mock_explicit_mods = 0;

    /* Ctrl+A must also deactivate strict pt_word */
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 150, true) ==
          ZMK_BEHAVIOR_OPAQUE, "strict activate 2");
    mock_event_count = 0;
    mock_explicit_mods = MOD_LCTL;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_A, 0, true, 160);
    CHECK(!chordis_is_pt_word_active(), "Ctrl+A must deactivate strict pt_word");
    expect_keycode_tap_at(0, LANG1, "LANG1 on Ctrl+A");
    mock_explicit_mods = 0;

    /* Mutually exclusive instances: activating pt_word_strict replaces pt_word
     * without emitting LANG1 */
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 200, true) ==
          ZMK_BEHAVIOR_OPAQUE, "activate normal pt_word");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 210, true) ==
          ZMK_BEHAVIOR_OPAQUE, "replace with strict pt_word");
    CHECK(chordis_is_pt_word_active(), "strict now active");
    CHECK(mock_event_count == 2, "must emit LANG2 only (no LANG1), got %d", mock_event_count);
    expect_keycode_tap_at(0, LANG2, "LANG2 on replacement");

    /* Manual deactivation blocked when binding release is pending */
    mock_binding_release_error = -EAGAIN;
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = A };
    struct zmk_behavior_binding_event ev = { .position = 9, .timestamp = 220 };
    CHECK(chordis_binding_release_or_defer(&stuck, ev) == -EAGAIN, "arm retry");
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 225, true) ==
          -EAGAIN, "manual deactivate blocked");
    CHECK(chordis_is_pt_word_active(), "still active on EAGAIN");
    mock_binding_release_error = 0;
    mock_advance_time(240);

    /* Now manual deactivation succeeds and emits LANG1 */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 250, true) ==
          ZMK_BEHAVIOR_OPAQUE, "manual deactivate");
    CHECK(!chordis_is_pt_word_active(), "deactivated");
    expect_keycode_tap_at(0, LANG1, "LANG1 on manual off");

    TEST_END();
}

/* ── 7b. behavior_cdis_passthrough_hold.c: passthrough hold ── */
static void test_cdis_passthrough_hold_lifecycle(void) {
    TEST_BEGIN("adapter pt_hold: commit, default-layer drag, overlap, pt_word coexistence, EAGAIN");

    mock_set_keymap_binding(10, "mkp", 1);
    mock_set_keymap_binding(15, "kp", X);
    mock_set_keymap_binding(16, "kp", C);
    mock_set_keymap_binding(30, "kp", SPACE);

    /* 1. Pre-activation commit: pending kana commits before passthrough activates,
     *    with zero OS IME keycodes emitted. */
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "buffer ka");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 15, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release ka before timeout");
    CHECK(mock_event_count == 0, "ka still pending before pt_hold");

    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold press");
    CHECK(chordis_is_passthrough_behavior_active(), "pt_hold active");
    CHECK(chordis_should_passthrough(), "passthrough active while pt_hold held");
    CHECK(mock_event_count == 4, "expected ka (4) and no IME keycode, got %d",
          mock_event_count);
    expect_romaji_at(0, "ka");

    /* 2. While held: HT char key, thumb key, and conditional passthrough all
     *    invoke layer-0 bindings directly; boundary-only keeps inner binding. */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 30, true) ==
          ZMK_BEHAVIOR_OPAQUE, "HT char passes through to default layer");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "mkp", 1, 0);

    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 35, true) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb passes through to default layer");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 40, false) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb release");
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", SPACE, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", SPACE, 0);

    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 45, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt wrapper falls back to default layer");
    CHECK(invoke_behavior("cdis_pt_ctrl", 0, 15, CHORDIS_TEST_LAYER, 50, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt wrapper release");
    expect_binding_at(3, MOCK_EVT_BINDING_PRESS, "kp", X, 0);
    expect_binding_at(4, MOCK_EVT_BINDING_RELEASE, "kp", X, 0);

    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 55, true) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only keeps inner binding during pt_hold");
    CHECK(invoke_behavior("cdis_bd_caps", 0, 16, CHORDIS_TEST_LAYER, 60, false) ==
          ZMK_BEHAVIOR_OPAQUE, "boundary-only release");
    expect_binding_at(5, MOCK_EVT_BINDING_PRESS, "caps_word", 0, CHORDIS_TEST_LAYER);
    expect_binding_at(6, MOCK_EVT_BINDING_RELEASE, "caps_word", 0, CHORDIS_TEST_LAYER);
    CHECK(mock_event_count == 7, "exact passthrough binding events, got %d",
          mock_event_count);

    /* 3. Drag / release-order safety: releasing pt_hold BEFORE releasing pos 10
     *    deactivates passthrough immediately yet still releases pos 10's saved
     *    default-layer binding cleanly. */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 70, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold release while dragged key still held");
    CHECK(!chordis_is_passthrough_behavior_active(), "pt_hold inactive after release");
    CHECK(!chordis_should_passthrough(), "passthrough inactive after release");
    CHECK(mock_event_count == 0, "no IME keycode emitted on pt_hold release");

    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 80, false) ==
          ZMK_BEHAVIOR_OPAQUE, "dragged key release after pt_hold release");
    CHECK(mock_event_count == 1, "saved default-layer release only, got %d",
          mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_RELEASE, "mkp", 1, 0);

    /* Normal kana input resumes cleanly */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "kana after pt_hold");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 120, false) ==
          ZMK_BEHAVIOR_OPAQUE, "kana release");
    mock_advance_time(250);
    CHECK(mock_event_count == 4, "normal ka output after pt_hold, got %d",
          mock_event_count);
    expect_romaji_at(0, "ka");

    /* 4. Overlapping positions, duplicate press, spurious release, OOB pos */
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 300, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold pos 35 press");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 36, CHORDIS_TEST_LAYER, 305, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold pos 36 press");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 36, CHORDIS_TEST_LAYER, 308, true) ==
          ZMK_BEHAVIOR_OPAQUE, "duplicate press on pos 36 ignored");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 310, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold pos 35 release");
    CHECK(chordis_is_passthrough_behavior_active(), "still active while pos 36 held");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 36, CHORDIS_TEST_LAYER, 320, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold pos 36 release");
    CHECK(!chordis_is_passthrough_behavior_active(), "inactive once both released");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 36, CHORDIS_TEST_LAYER, 325, false) ==
          ZMK_BEHAVIOR_OPAQUE, "extra release safe no-op");
    CHECK(!chordis_is_passthrough_behavior_active(), "no underflow on extra release");
    CHECK(invoke_behavior("cdis_pt_hold", 0, ZMK_KEYMAP_LEN, CHORDIS_TEST_LAYER, 330, true) ==
          ZMK_BEHAVIOR_OPAQUE, "OOB press safely ignored");
    CHECK(!chordis_is_passthrough_behavior_active(), "OOB press does not acquire");
    CHECK(invoke_behavior("cdis_pt_hold", 0, ZMK_KEYMAP_LEN, CHORDIS_TEST_LAYER, 335, false) ==
          ZMK_BEHAVIOR_OPAQUE, "OOB release safely ignored");

    /* 5. Coexistence with &cdis_pt_word via shared refcount */
    mock_dispatch_emitted_keycodes = true;
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 400, true) ==
          ZMK_BEHAVIOR_OPAQUE, "activate pt_word");
    CHECK(chordis_is_pt_word_active(), "pt_word active");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 410, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold press during pt_word");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 420, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold release during pt_word");
    CHECK(chordis_is_pt_word_active(), "pt_word remains active after pt_hold release");
    CHECK(chordis_is_passthrough_behavior_active(), "passthrough stays active for pt_word");
    CHECK(mock_event_count == 0, "no spurious IME events during coexistence");
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 430, true) ==
          ZMK_BEHAVIOR_OPAQUE, "deactivate pt_word");
    CHECK(!chordis_is_pt_word_active(), "pt_word deactivated");
    CHECK(!chordis_is_passthrough_behavior_active(), "passthrough fully inactive");

    /* 6. Release-pending guard: press returns -EAGAIN without acquiring */
    mock_binding_release_error = -EAGAIN;
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = A };
    struct zmk_behavior_binding_event ev = { .position = 9, .timestamp = 500 };
    CHECK(chordis_binding_release_or_defer(&stuck, ev) == -EAGAIN, "arm retry");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 505, true) ==
          -EAGAIN, "pt_hold press blocked while release pending");
    CHECK(!chordis_is_passthrough_behavior_active(), "must not acquire on EAGAIN");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 510, false) ==
          ZMK_BEHAVIOR_OPAQUE, "release after blocked press is safe no-op");
    mock_binding_release_error = 0;
    mock_advance_time(530);
    CHECK(!chordis_binding_release_pending(), "retry cleared");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 540, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold recovers after retry cleared");
    CHECK(chordis_is_passthrough_behavior_active(), "acquired after recovery");
    CHECK(invoke_behavior("cdis_pt_hold", 0, 35, CHORDIS_TEST_LAYER, 550, false) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_hold cleanup release");
    CHECK(!chordis_is_passthrough_behavior_active(), "cleanly released");

    TEST_END();
}

/* ── 8. behavior_cdis_kana.c ──────────────────────────────── */
static void test_cdis_kana_behavior(void) {
    TEST_BEGIN("adapter kana: output and release-pending suppression");

    CHECK(invoke_behavior("cdis_kana", KANA_GA, 31, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "kana press");
    CHECK(mock_event_count == 4, "expected ga (4 events)");
    expect_romaji_at(0, "ga");

    mock_binding_release_error = -EAGAIN;
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = A };
    struct zmk_behavior_binding_event ev = { .position = 9, .timestamp = 20 };
    CHECK(chordis_binding_release_or_defer(&stuck, ev) == -EAGAIN, "arm retry");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_kana", KANA_GA, 31, CHORDIS_TEST_LAYER, 25, true) ==
          ZMK_BEHAVIOR_OPAQUE, "kana suppressed while release pending");
    CHECK(mock_event_count == 0, "must emit nothing while release pending");
    mock_binding_release_error = 0;
    mock_advance_time(40);

    TEST_END();
}

/* ── 9. External passthrough-behaviors provider ABI ───────── */
static void test_external_passthrough_provider_abi(void) {
    TEST_BEGIN("adapter passthrough_state: external provider bool active ABI");

    mock_set_keymap_binding(5, "kp", A);
    CHECK(!chordis_is_passthrough_behavior_active(), "initially inactive");
    CHECK(!chordis_should_passthrough(), "passthrough initially false");

    mock_ext_pt_provider_state.active = true;
    CHECK(chordis_is_passthrough_behavior_active(), "provider active reflected");
    CHECK(chordis_should_passthrough(), "passthrough true when provider active");

    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "char passes through when provider active");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", A, 0);
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 20, false) ==
          ZMK_BEHAVIOR_OPAQUE, "char release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", A, 0);

    mock_ext_pt_provider_state.active = false;
    CHECK(!chordis_is_passthrough_behavior_active(), "provider inactive again");

    TEST_END();
}

/* ── 10. chordis_keycode_listener: auto-off-keys ──────────── */
static void test_auto_off_keycode_listener(void) {
    TEST_BEGIN("listener auto-off: Cmd+Space deferred off, IME-only, and non-match");

    /* Activate layer 2 via source 1 */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "enable source 1 (layer 2)");
    /* Buffer kana ("ka") */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "buffer ka");

    /* Non-matching shortcut Cmd+C does NOT arm auto-off */
    mock_explicit_mods = MOD_LGUI;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_C, 0, true, 30);
    CHECK(!chordis_engine_is_pending_off(), "Cmd+C must not arm auto-off");

    /* Matching shortcut Cmd+Space arms deferred auto-off */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 40);
    CHECK(chordis_engine_is_pending_off(), "Cmd+Space must arm auto-off");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) != 0,
          "layer stays active while Cmd held");

    /* Releasing Cmd triggers keycode listener -> schedules pending-off work */
    mock_explicit_mods = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_RIGHT_GUI, 0, false, 50);
    mock_advance_time(50);
    CHECK(!chordis_engine_is_pending_off(), "auto-off completed");
    CHECK((mock_active_layers_mask & (1u << CHORDIS_TEST_LAYER)) == 0,
          "layer 2 deactivated");
    CHECK(local_source_last == 0, "local source notified 0");
    CHECK(chordis_get_current_source_id() == 0, "current source_id == 0");
    CHECK(mock_event_count == 6, "expected ka (4) + LANG2 (2), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_keycode_tap_at(4, LANG2, "LANG2 from auto-off");

    /* Inactive mode: Cmd+Space does nothing */
    mock_event_count = 0;
    mock_explicit_mods = MOD_RGUI;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 100);
    CHECK(!chordis_engine_is_pending_off(), "inactive mode ignores auto-off");

    /* Default-layer IME-only mode (host_ime_on=true, active_layer=-1):
     * Cmd+Space arms auto-off and emits LANG2 on release. */
    chordis_engine_set_sync_state(true, true);
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 110);
    CHECK(chordis_engine_is_pending_off(), "IME-only mode arms auto-off");
    mock_explicit_mods = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_RIGHT_GUI, 0, false, 120);
    mock_advance_time(120);
    CHECK(!chordis_engine_is_host_ime_on(), "host_ime_on cleared");
    CHECK(mock_event_count == 2, "expected LANG2 in IME-only auto-off");
    expect_keycode_tap_at(0, LANG2, "LANG2 in IME-only auto-off");

    TEST_END();
}

/* ── 11. chordis_keycode_listener: press-based require-prior-idle-ms ── */
static void test_keycode_press_listener_prior_idle(void) {
    TEST_BEGIN("listener keycode_press: gates HT require-prior-idle-ms (press-based)");

    chordis_engine_set_require_prior_idle_global(100);

    /* Non-modifier keycode pressed at t=50 updates last_tapped */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_A, 0, true, 50);

    /* HT key pressed at t=100 (50ms < 100ms idle) -> forced tap (has_hold stripped),
     * so normal char timeout (100ms -> t=200) emits "sa" and never activates LSHFT. */
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 100, true) ==
          ZMK_BEHAVIOR_OPAQUE, "ht press within prior-idle");
    mock_advance_time(300);
    CHECK(!chordis_is_hold_active(), "must NOT activate LSHFT hold (gated to tap)");
    CHECK(mock_event_count == 4, "gated tap emits sa at char timeout, got %d",
          mock_event_count);
    expect_romaji_at(0, "sa");
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 310, false) ==
          ZMK_BEHAVIOR_OPAQUE, "ht release after gated hold");

    /* Modifier-only keycode press at t=580 must NOT update last_tapped */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_LEFT_GUI, 0, true, 580);

    /* Press again at t=600 (>100ms after last non-mod tap at t=100) -> hold activates at 780ms */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 600, true) ==
          ZMK_BEHAVIOR_OPAQUE, "ht press after idle satisfied");
    mock_advance_time(780);
    CHECK(mock_event_count == 1, "hold activates after prior-idle satisfied");
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LSHFT, CHORDIS_TEST_LAYER);
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 800, false) ==
          ZMK_BEHAVIOR_OPAQUE, "ht release");
    expect_binding_at(1, MOCK_EVT_BINDING_RELEASE, "kp", LSHFT, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── 12. chordis_char_combo DT registration (2-key and 3-key) ── */
static void test_dt_char_combo_2key_and_3key(void) {
    TEST_BEGIN("chordis_char_combo DT: registers 2-key and 3-key combo-set entries");

    uint32_t k_no[CHORDIS_KANA_SLOTS] = { KANA_NO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_mo[CHORDIS_KANA_SLOTS] = { KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    struct zmk_behavior_binding_event e1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 0 };
    struct zmk_behavior_binding_event e2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 15 };
    struct zmk_behavior_binding_event e2_rel = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 35 };
    struct zmk_behavior_binding_event e1_rel = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 45 };

    /* 2-key combo registered without kana-c: NO + MO -> ME */
    chordis_on_char_pressed(k_no, e1, NULL);
    chordis_on_char_pressed(k_mo, e2, NULL);
    chordis_on_char_released(e2_rel);
    chordis_on_char_released(e1_rel);
    CHECK(mock_event_count == 4, "2-key DT combo emits me, got %d", mock_event_count);
    expect_romaji_at(0, "me");

    /* Direct 3-key combo registered with kana-c: TE + HANDAKUTEN_R + I -> TI2 (thi) */
    mock_event_count = 0;
    uint32_t k_te[CHORDIS_KANA_SLOTS] = { KANA_TE, KANA_RI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_hd[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_KUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_R };
    uint32_t k_i[CHORDIS_KANA_SLOTS]  = { KANA_I, KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE };
    struct zmk_behavior_binding_event p1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 100 };
    struct zmk_behavior_binding_event p2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 115 };
    struct zmk_behavior_binding_event p3 = { .layer = CHORDIS_TEST_LAYER, .position = 12, .timestamp = 130 };
    struct zmk_behavior_binding_event r3 = { .layer = CHORDIS_TEST_LAYER, .position = 12, .timestamp = 150 };
    struct zmk_behavior_binding_event r2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 160 };
    struct zmk_behavior_binding_event r1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 170 };

    chordis_on_char_pressed(k_te, p1, NULL);
    chordis_on_char_pressed(k_hd, p2, NULL);
    CHECK(mock_event_count == 0, "3-key DT combo stays pending on 2 keys");
    chordis_on_char_pressed(k_i, p3, NULL);
    CHECK(mock_event_count == 6, "3-key DT combo emits thi, got %d", mock_event_count);
    expect_romaji_at(0, "thi");
    chordis_on_char_released(r3);
    chordis_on_char_released(r2);
    chordis_on_char_released(r1);

    /* Behavior-binding 2-key combo registered with bindings = <&cdis_src 0>
     * and match-mode = "unshifted-only": NU/MA + NE/TI. */
    mock_event_count = 0;
    uint32_t k_nu[CHORDIS_KANA_SLOTS] = { KANA_NU, KANA_MA, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ne[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_TI, KANA_NONE, KANA_NONE, KANA_NONE };
    struct zmk_behavior_binding_event fp = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 250 };
    struct zmk_behavior_binding_event gp = { .layer = CHORDIS_TEST_LAYER, .position = 14, .timestamp = 265 };
    struct zmk_behavior_binding_event gr = { .layer = CHORDIS_TEST_LAYER, .position = 14, .timestamp = 285 };
    struct zmk_behavior_binding_event fr = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 295 };

    chordis_on_char_pressed(k_nu, fp, NULL);
    chordis_on_char_pressed(k_ne, gp, NULL);
    chordis_on_char_released(gr);
    chordis_on_char_released(fr);
    CHECK(mock_event_count == 2,
          "DT binding combo tapped &cdis_src 0 (press+release), got %d events", mock_event_count);
    CHECK(mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              mock_event_log[0].behavior_dev != NULL &&
              strcmp(mock_event_log[0].behavior_dev, "cdis_src") == 0 &&
              mock_event_log[0].value == 0,
          "DT binding combo pressed cdis_src 0");
    CHECK(mock_event_log[1].kind == MOCK_EVT_BINDING_RELEASE &&
              mock_event_log[1].behavior_dev != NULL &&
              strcmp(mock_event_log[1].behavior_dev, "cdis_src") == 0 &&
              mock_event_log[1].value == 0,
          "DT binding combo released cdis_src 0");

    /* Shifted NU+NE must NOT trigger unshifted-only &cdis_src 0: emits "mati". */
    mock_event_count = 0;
    struct zmk_behavior_binding thumb_tap = { .behavior_dev = "kp", .param1 = SPACE, .param2 = 0 };
    struct zmk_behavior_binding_event tp  = { .layer = CHORDIS_TEST_LAYER, .position = 30, .timestamp = 400 };
    struct zmk_behavior_binding_event sfp = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 410 };
    struct zmk_behavior_binding_event sgp = { .layer = CHORDIS_TEST_LAYER, .position = 14, .timestamp = 420 };
    struct zmk_behavior_binding_event sgr = { .layer = CHORDIS_TEST_LAYER, .position = 14, .timestamp = 440 };
    struct zmk_behavior_binding_event sfr = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 450 };
    struct zmk_behavior_binding_event tr  = { .layer = CHORDIS_TEST_LAYER, .position = 30, .timestamp = 460 };

    chordis_on_thumb_pressed(CHORDIS_SHIFT_0, &thumb_tap, tp);
    chordis_on_char_pressed(k_nu, sfp, NULL);
    chordis_on_char_pressed(k_ne, sgp, NULL);
    chordis_on_char_released(sgr);
    chordis_on_char_released(sfr);
    chordis_on_thumb_released(CHORDIS_SHIFT_0, tr);
    CHECK(mock_event_count == 8,
          "shifted NU+NE emitted mati (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "mati");

    TEST_END();
}

/* ── 13. E2E ZMK position-event capture/replay pipeline ──────── */

struct e2e_active_slot {
    bool active;
    uint32_t layer;
    struct zmk_behavior_binding binding;
};

static struct e2e_active_slot e2e_active[MOCK_KEYMAP_SIZE];

static bool e2e_resolve_layer_binding(uint32_t pos, uint32_t *out_layer,
                                      struct zmk_behavior_binding *out_binding) {
    int top = (int)zmk_keymap_highest_layer_active();
    for (int l = top; l >= 0; l--) {
        if (l > 0 && !zmk_keymap_layer_active((zmk_keymap_layer_id_t)l)) {
            continue;
        }
        const struct zmk_behavior_binding *b =
            zmk_keymap_get_layer_binding_at_idx((zmk_keymap_layer_id_t)l, pos);
        if (b == NULL || b->behavior_dev == NULL) {
            continue;
        }
        if (strcmp(b->behavior_dev, "trans") == 0) {
            continue;
        }
        *out_layer = (uint32_t)l;
        *out_binding = *b;
        return true;
    }
    return false;
}

static int e2e_dispatch_binding(const struct zmk_behavior_binding *binding,
                                struct zmk_behavior_binding_event ev,
                                bool pressed) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    if (dev != NULL && dev->api != NULL) {
        const struct behavior_driver_api *api =
            (const struct behavior_driver_api *)dev->api;
        return pressed ? api->binding_pressed((struct zmk_behavior_binding *)binding, ev)
                       : api->binding_released((struct zmk_behavior_binding *)binding, ev);
    }
    return zmk_behavior_invoke_binding((struct zmk_behavior_binding *)binding, ev, pressed);
}

static int e2e_position_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev == NULL || ev->position >= MOCK_KEYMAP_SIZE) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    uint32_t pos = ev->position;
    if (ev->state) {
        uint32_t layer = 0;
        struct zmk_behavior_binding binding;
        if (!e2e_resolve_layer_binding(pos, &layer, &binding)) {
            return ZMK_EV_EVENT_BUBBLE;
        }
        e2e_active[pos].active = true;
        e2e_active[pos].layer = layer;
        e2e_active[pos].binding = binding;
        struct zmk_behavior_binding_event bev = {
            .layer = layer,
            .position = pos,
            .timestamp = ev->timestamp,
        };
        (void)e2e_dispatch_binding(&binding, bev, true);
    } else {
        if (!e2e_active[pos].active) {
            return ZMK_EV_EVENT_BUBBLE;
        }
        uint32_t layer = e2e_active[pos].layer;
        struct zmk_behavior_binding binding = e2e_active[pos].binding;
        e2e_active[pos].active = false;
        struct zmk_behavior_binding_event bev = {
            .layer = layer,
            .position = pos,
            .timestamp = ev->timestamp,
        };
        (void)e2e_dispatch_binding(&binding, bev, false);
    }
    return ZMK_EV_EVENT_HANDLED;
}

static void e2e_press(uint32_t pos, int64_t ts) {
    mock_set_time(ts);
    mock_dispatch_position_event(pos, true, ts);
}

static void e2e_release(uint32_t pos, int64_t ts) {
    mock_set_time(ts);
    mock_dispatch_position_event(pos, false, ts);
}

static void e2e_register_combos_once(void) {
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;
    /* Naginata-style combos:
     *   KU + DAKUTEN_L -> GU
     *   SI + YO -> SYO, SYO + DAKUTEN_L -> ZYO (3-key chain) */
    chordis_register_char_combo(KANA_KU, KANA_DAKUTEN_L, KANA_GU);
    chordis_register_char_combo(KANA_SI, KANA_YO, KANA_SYO);
    chordis_register_char_combo(KANA_SYO, KANA_DAKUTEN_L, KANA_ZYO);
}

/* Shared E2E keymap positions */
enum e2e_pos {
    POS_W        = 1,   /* Left: cdis_plain (KA) / base W */
    POS_E        = 2,   /* Left: cdis_si_plain (SI) / base E */
    POS_R        = 3,   /* Left: cdis_yo_plain (YO) / base R */
    POS_V        = 4,   /* Left: cdis_ku (KU) / base V — same-hand combo with F */
    POS_X        = 5,   /* Left: cdis_plain (KA) / base X */
    POS_A        = 10,  /* Left: cdis_ht_a_lgui (RO/GA/ZA, LGUI, balanced, tor, R) */
    POS_D        = 11,  /* Left: cdis_ht_d_lshft (TO, LSHFT, balanced, tor, R) */
    POS_F        = 12,  /* Left: cdis_ht_f_lctrl (KA/GA/ZA/DAKU_L, LCTRL, balanced, tt=280, grace=45, R) */
    POS_S        = 13,  /* Left: cdis_ht_tap_pref (TA, LCTRL, tap-preferred, tt=200) */
    POS_G_MO     = 14,  /* Left: cdis_ht_mo (SI, &mo 4, balanced, tt=200) */
    POS_A_NOTOR  = 15,  /* Left: cdis_ht_no_tor (RO, LGUI, balanced, tor=false, R) */
    POS_H_QT_PI  = 16,  /* cdis_ht_qt_pi (HA, LGUI, balanced, qt=150, pi=120) */

    POS_H        = 20,  /* Right: cdis_ku (KU) / base H / L4 N1 */
    POS_J        = 21,  /* Right: cdis_ht_j_rctrl (TO/DAKU_R, RCTRL, balanced, L) / base J / L4 N2 */
    POS_I        = 22,  /* Right: cdis_plain (KA) / base I / L4 N3 */
    POS_K        = 23,  /* Right: cdis_plain (KA) / base K */
    POS_ENTER    = 24,  /* Right: &trans -> base kp ENTER */

    POS_THUMB_L  = 29,  /* Left thumb (OUTSIDE R trigger set): cdis_thumb_l / base SPACE */
    POS_THUMB_R  = 30,  /* Right thumb (INSIDE R trigger set): cdis_thumb_r / base SPACE */
    POS_LT_EXT   = 31,  /* External &trans -> base lt 4 */
};

static void e2e_setup_keymap(void) {
    e2e_register_combos_once();
    memset(e2e_active, 0, sizeof(e2e_active));

    mock_active_layers_mask = 1u | (1u << CHORDIS_TEST_LAYER);
    chordis_set_active_layer(CHORDIS_TEST_LAYER);
    mock_e2e_behavior_effects = true;
    mock_dispatch_emitted_keycodes = true;
    mock_set_downstream_position_listener(e2e_position_listener);

    /* Layer 0 (base) */
    mock_set_keymap_binding(POS_W,       "kp", W);
    mock_set_keymap_binding(POS_E,       "kp", E);
    mock_set_keymap_binding(POS_R,       "kp", R);
    mock_set_keymap_binding(POS_V,       "kp", V);
    mock_set_keymap_binding(POS_X,       "kp", X);
    mock_set_keymap_binding(POS_A,       "kp", A);
    mock_set_keymap_binding(POS_D,       "kp", D);
    mock_set_keymap_binding(POS_F,       "kp", F);
    mock_set_keymap_binding(POS_S,       "kp", S);
    mock_set_keymap_binding(POS_G_MO,    "kp", G);
    mock_set_keymap_binding(POS_A_NOTOR, "kp", A);
    mock_set_keymap_binding(POS_H_QT_PI, "kp", H);
    mock_set_keymap_binding(POS_H,       "kp", H);
    mock_set_keymap_binding(POS_J,       "kp", J);
    mock_set_keymap_binding(POS_I,       "kp", I);
    mock_set_keymap_binding(POS_K,       "kp", K);
    mock_set_keymap_binding(POS_ENTER,   "kp", ENTER);
    mock_set_keymap_binding(POS_THUMB_L, "kp", SPACE);
    mock_set_keymap_binding(POS_THUMB_R, "kp", SPACE);
    mock_set_keymap_binding(POS_LT_EXT,  "lt", 4);

    /* Layer 2 (Chordis) */
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_W,       "cdis_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_E,       "cdis_si_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_R,       "cdis_yo_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_V,       "cdis_ku", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_X,       "cdis_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_A,       "cdis_ht_a_lgui", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_D,       "cdis_ht_d_lshft", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_F,       "cdis_ht_f_lctrl", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_S,       "cdis_ht_tap_pref", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_G_MO,    "cdis_ht_mo", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_A_NOTOR, "cdis_ht_no_tor", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_H_QT_PI, "cdis_ht_qt_pi", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_H,       "cdis_ku", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_J,       "cdis_ht_j_rctrl", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_I,       "cdis_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_K,       "cdis_plain", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_ENTER,   "trans", 0);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_THUMB_L, "cdis_thumb_l", SPACE);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_THUMB_R, "cdis_thumb_r", SPACE);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_LT_EXT,  "trans", 0);

    /* Layer 4 (Num/Nav layer activated by &mo 4) */
    mock_set_layer_keymap_binding(4, POS_H, "kp", N1);
    mock_set_layer_keymap_binding(4, POS_J, "kp", N2);
    mock_set_layer_keymap_binding(4, POS_I, "kp", N3);
}

/* ── E2E 1: Basic flavors (balanced vs tap-preferred) ──────── */
static void test_e2e_ht_flavors_balanced_and_tap_preferred(void) {
    TEST_BEGIN("E2E flavor: balanced nested/crossing & tap-preferred nested/timeout");
    e2e_setup_keymap();

    /* 1a. balanced nested release < tapping-term -> immediate HOLD + Mod+I */
    e2e_press(POS_A, 10);
    e2e_press(POS_I, 30);
    CHECK(mock_event_count == 0, "events captured while A undecided");
    e2e_release(POS_I, 60);
    CHECK(chordis_is_hold_active(), "balanced nested release resolves HOLD immediately");
    CHECK(mock_event_count == 3, "LGUI press + I press + I release, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LGUI, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_A, 90);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LGUI, CHORDIS_TEST_LAYER);
    CHECK(!chordis_is_hold_active(), "LGUI released");

    /* 1b. balanced crossing release (A up before I up) -> TAP "ro" + "ka" */
    mock_event_count = 0;
    e2e_press(POS_A, 300);
    e2e_press(POS_I, 320);
    e2e_release(POS_A, 340);
    e2e_release(POS_I, 360);
    mock_advance_time(500);
    CHECK(!chordis_is_hold_active(), "crossing release must be TAP");
    CHECK(mock_event_count == 8, "expected ro + ka (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ro");
    expect_romaji_at(4, "ka");

    /* 1c. tap-preferred nested release < tapping-term -> TAP "ta" + "ka" */
    mock_event_count = 0;
    e2e_press(POS_S, 700);
    e2e_press(POS_I, 720);
    e2e_release(POS_I, 750);
    e2e_release(POS_S, 780);
    mock_advance_time(1000);
    CHECK(!chordis_is_hold_active(), "tap-preferred nested < tt must be TAP");
    CHECK(mock_event_count == 8, "expected ta + ka (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ta");
    expect_romaji_at(4, "ka");

    /* 1d. tap-preferred nested held past tapping-term -> HOLD LCTRL + I */
    mock_event_count = 0;
    e2e_press(POS_S, 1200);
    e2e_press(POS_I, 1220);
    e2e_release(POS_I, 1250);
    mock_advance_time(1399);
    CHECK(mock_event_count == 0, "tap-preferred waits until tapping-term");
    mock_advance_time(1400);
    CHECK(chordis_is_hold_active(), "tap-preferred promotes on tapping-term");
    CHECK(mock_event_count == 3, "LCTRL press + I press/release, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_S, 1450);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    /* 1e. Global defaults: cdis_ht (flavor=inherit, trigger={20,21}, tor=false)
     * inherits default-hold-tap-flavor=tap-preferred and default-hold-trigger-on-release=true */
    mock_event_count = 0;
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, POS_X, "cdis_ht", 0);
    chordis_engine_set_ht_defaults(CHORDIS_HT_FLAVOR_TAP_PREFERRED, true);
    e2e_press(POS_X, 1700);
    e2e_press(POS_H, 1720); /* pos 20 is in cdis_ht trigger set */
    e2e_release(POS_H, 1740);
    e2e_release(POS_X, 1760); /* < tt=180, inherited tap-preferred -> TAP "sa" + "ku" */
    mock_advance_time(2000);
    CHECK(!chordis_is_hold_active(), "inherited tap-preferred nested < tt must be TAP");
    CHECK(mock_event_count == 8, "expected sa + ku (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "sa");
    expect_romaji_at(4, "ku");

    TEST_END();
}

/* ── E2E 2: Naginata char combo coexistence (balanced) ─────── */
static void test_e2e_naginata_combo_vs_hold_balanced(void) {
    TEST_BEGIN("E2E Naginata: same-hand combo, cross-hand grace vs HOLD, max-gap, 3rd key");
    e2e_setup_keymap();

    /* 2a. Same-hand combo (F pos 12 + V pos 4, outside R trigger set): 0ms grace -> "gu" */
    e2e_press(POS_F, 0);
    e2e_press(POS_V, 15);
    e2e_release(POS_V, 40);
    CHECK(!chordis_is_hold_active(), "same-hand partner forces immediate TAP");
    CHECK(mock_event_count == 4, "same-hand combo emits gu immediately, got %d", mock_event_count);
    expect_romaji_at(0, "gu");
    e2e_release(POS_F, 80);

    /* 2b. Cross-hand combo (F + H): F released within 45ms grace -> combo "gu" */
    mock_event_count = 0;
    e2e_press(POS_F, 300);
    e2e_press(POS_H, 320);
    e2e_release(POS_H, 360);
    CHECK(mock_event_count == 0, "ambiguous cross-hand combo waits 45ms grace");
    e2e_release(POS_F, 390); /* 30ms < 45ms grace */
    CHECK(!chordis_is_hold_active(), "F released within grace -> TAP");
    CHECK(mock_event_count == 4, "combo gu emitted, got %d", mock_event_count);
    expect_romaji_at(0, "gu");

    /* 2c. Cross-hand combo (F + H): F held past 45ms grace (< tt 280ms!) -> LCTRL + H */
    mock_event_count = 0;
    e2e_press(POS_F, 600);
    e2e_press(POS_H, 620);
    e2e_release(POS_H, 660);
    mock_advance_time(704);
    CHECK(mock_event_count == 0, "still in grace at 44ms");
    mock_advance_time(705); /* 660 + 45 = 705 < 600 + 280 */
    CHECK(chordis_is_hold_active(), "grace expiry resolves balanced HOLD before tt");
    CHECK(mock_event_count == 3, "LCTRL + H press/release, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", H, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", H, 0);
    e2e_release(POS_F, 740);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    /* 2d. H↓ - F↓ > combo-max-gap-ms -> NOT combo-ambiguous, immediate LCTRL+H on H↑ */
    mock_event_count = 0;
    chordis_engine_set_combo_rollover_for_test(50, 2, 20);
    e2e_press(POS_F, 1000);
    e2e_press(POS_H, 1080); /* gap=80 > 50 */
    e2e_release(POS_H, 1110);
    CHECK(chordis_is_hold_active(), "gap > combo_max_gap skips grace -> immediate HOLD");
    CHECK(mock_event_count == 3, "immediate LCTRL + H, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", H, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", H, 0);
    e2e_release(POS_F, 1150);
    chordis_engine_set_combo_rollover_for_test(0, 2, 20);

    /* 2e. Crossing release (F↑ first): simultaneous -> "gu", rollover -> "ka" + "ku" */
    mock_event_count = 0;
    e2e_press(POS_F, 1500);
    e2e_press(POS_H, 1515);
    e2e_release(POS_F, 1545);
    e2e_release(POS_H, 1560);
    CHECK(mock_event_count == 4, "simultaneous crossing -> gu, got %d", mock_event_count);
    expect_romaji_at(0, "gu");

    mock_event_count = 0;
    e2e_press(POS_F, 2000);
    e2e_press(POS_H, 2090); /* long solo before overlap (90ms) */
    e2e_release(POS_F, 2105); /* tiny overlap (15ms) -> rollover */
    e2e_release(POS_H, 2160);
    mock_advance_time(2500);
    CHECK(mock_event_count == 8, "rollover crossing -> ka + ku, got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_romaji_at(4, "ku");

    /* 2f. Non-combo 3rd key pressed during grace -> immediate LCTRL + H + 3rd key */
    mock_event_count = 0;
    e2e_press(POS_F, 3000);
    e2e_press(POS_H, 3020);
    e2e_release(POS_H, 3050); /* enters 45ms grace (until 3095) */
    CHECK(mock_event_count == 0, "in grace before 3rd key");
    e2e_press(POS_I, 3065); /* non-combo 3rd key interrupts grace */
    CHECK(chordis_is_hold_active(), "non-combo 3rd key forces immediate HOLD");
    CHECK(mock_event_count == 4, "LCTRL + H(down/up) + I(down), got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", H, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", H, 0);
    expect_binding_at(3, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    e2e_release(POS_I, 3080);
    e2e_release(POS_F, 3100);
    expect_binding_at(4, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    expect_binding_at(5, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── E2E 3: 3-key chain combo + prior plain + later HT combo ─ */
static void test_e2e_naginata_3key_chain_and_prior_plain(void) {
    TEST_BEGIN("E2E Naginata: 3-key chain combo with HT & prior plain + later HT");
    e2e_setup_keymap();

    /* 3a. 3-key chain combo: F(HT DAKUTEN_L) -> E(SI) -> R(YO) -> TAP wins, "zyo" */
    e2e_press(POS_F, 0);
    e2e_press(POS_E, 15);
    e2e_press(POS_R, 30);
    CHECK(!chordis_is_hold_active(), "3-key chain resolves HT as TAP");
    CHECK(mock_event_count == 6, "expected zyo (6 events), got %d", mock_event_count);
    expect_romaji_at(0, "zyo");
    e2e_release(POS_R, 50);
    e2e_release(POS_E, 60);
    e2e_release(POS_F, 70);
    mock_advance_time(400);
    CHECK(!chordis_is_hold_active(), "no stray hold after 3-key chain");

    /* 3b. Prior plain H(KU) + later HT F(LCTRL/DAKUTEN_L): F↑ within grace -> "gu" */
    mock_event_count = 0;
    e2e_press(POS_H, 500);
    e2e_press(POS_F, 520);
    e2e_release(POS_H, 550); /* starts 45ms grace (until 595) */
    e2e_release(POS_F, 575); /* within grace -> combo "gu" */
    CHECK(!chordis_is_hold_active(), "prior plain + F tap -> combo");
    CHECK(mock_event_count == 4, "expected gu, got %d", mock_event_count);
    expect_romaji_at(0, "gu");

    /* 3c. Prior plain H(KU) + later HT F(LCTRL): F held past grace -> "ku" BEFORE LCTRL */
    mock_event_count = 0;
    e2e_press(POS_H, 800);
    e2e_press(POS_F, 820);
    e2e_release(POS_H, 850); /* starts 45ms grace until 895 */
    mock_advance_time(894);
    CHECK(mock_event_count == 0, "waiting prior-plain grace");
    mock_advance_time(895);
    CHECK(chordis_is_hold_active(), "F promoted to LCTRL after committing prior ku");
    CHECK(mock_event_count == 5, "expected ku (4) + LCTRL press (1), got %d", mock_event_count);
    expect_romaji_at(0, "ku");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    e2e_release(POS_F, 950);
    expect_binding_at(5, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── E2E 4: Home-row cross-hand, same-hand multi-mod & rolls ─ */
static void test_e2e_home_row_cross_hand_and_multimod(void) {
    TEST_BEGIN("E2E home-row: cross-hand HT shortcut, same-hand multi-mod, HT roll, tor");
    e2e_setup_keymap();

    /* 4a. Cross-hand HT shortcut: F(LCTRL)↓ -> J(RCTRL)↓ -> J↑ -> F↑ => LCTRL + J (no romaji!) */
    e2e_press(POS_F, 0);
    e2e_press(POS_J, 20);
    e2e_release(POS_J, 50);
    CHECK(chordis_is_hold_active(), "F resolved HOLD on J nested release");
    CHECK(mock_event_count == 3, "LCTRL + J press/release only, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", J, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", J, 0);
    e2e_release(POS_F, 80);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    /* 4b. Same-hand multi-mod: A(LGUI)↓ -> D(LSHFT)↓ -> I↓ -> I↑ with hold-trigger-on-release */
    mock_event_count = 0;
    e2e_press(POS_A, 300);
    e2e_press(POS_D, 320);
    e2e_press(POS_I, 340);
    CHECK(mock_event_count == 0, "all captured until release");
    e2e_release(POS_I, 370);
    CHECK(chordis_is_hold_active(), "both A(LGUI) and D(LSHFT) resolved to HOLD");
    CHECK((mock_explicit_mods & (MOD_LGUI | MOD_LSFT)) == (MOD_LGUI | MOD_LSFT),
          "both LGUI and LSHFT must be active, mods=0x%x", mock_explicit_mods);
    CHECK(mock_event_count == 4, "LGUI + LSHFT + I press + I release, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LGUI, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", LSHFT, CHORDIS_TEST_LAYER);
    expect_binding_at(2, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_D, 400);
    e2e_release(POS_A, 410);
    expect_binding_at(4, MOCK_EVT_BINDING_RELEASE, "kp", LSHFT, CHORDIS_TEST_LAYER);
    expect_binding_at(5, MOCK_EVT_BINDING_RELEASE, "kp", LGUI, CHORDIS_TEST_LAYER);
    CHECK(!chordis_is_hold_active() && mock_explicit_mods == 0, "all mods cleared");

    /* 4c. Continuous HT roll: A(TAP) -> D(HOLD) + I: A↓ -> D↓ -> A↑ -> I↓ -> I↑ => "ro" then LSHFT+I */
    mock_event_count = 0;
    e2e_press(POS_A, 700);
    e2e_press(POS_D, 720);
    e2e_release(POS_A, 740); /* A resolves TAP, replays D↓ -> D becomes undecided_ht */
    e2e_press(POS_I, 760);
    e2e_release(POS_I, 790); /* D resolves HOLD (LSHFT), commits pending "ro" first, then LSHFT+I! */
    CHECK(chordis_is_hold_active(), "D resolved to LSHFT HOLD");
    CHECK(mock_event_count == 7, "expected ro (4) + LSHFT (1) + I down/up (2), got %d", mock_event_count);
    expect_romaji_at(0, "ro");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "kp", LSHFT, CHORDIS_TEST_LAYER);
    expect_binding_at(5, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    expect_binding_at(6, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_D, 820);
    expect_binding_at(7, MOCK_EVT_BINDING_RELEASE, "kp", LSHFT, CHORDIS_TEST_LAYER);

    /* 4d. Without hold-trigger-on-release: same-hand press D forces A_NOTOR to TAP immediately */
    mock_event_count = 0;
    e2e_press(POS_A_NOTOR, 1100);
    e2e_press(POS_D, 1120); /* pos 11 not in trigger set & tor=false -> forced TAP */
    e2e_press(POS_I, 1140);
    e2e_release(POS_I, 1170);
    /* A_NOTOR became TAP ("ro"), while D (which HAS tor) became HOLD (LSHFT) + I */
    CHECK(mock_event_count == 7, "expected ro (4) + LSHFT (1) + I down/up (2), got %d", mock_event_count);
    expect_romaji_at(0, "ro");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "kp", LSHFT, CHORDIS_TEST_LAYER);
    expect_binding_at(5, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    expect_binding_at(6, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_D, 1190);
    e2e_release(POS_A_NOTOR, 1200);

    /* 4e. With hold-trigger-on-release: same-hand 2-key nested A↓ -> W↓ -> W↑ -> TAP */
    mock_event_count = 0;
    e2e_press(POS_A, 1500);
    e2e_press(POS_W, 1520);
    e2e_release(POS_W, 1550); /* first_other_released_pos = POS_W (not in trigger) -> forced TAP */
    e2e_release(POS_A, 1580);
    mock_advance_time(1700);
    CHECK(!chordis_is_hold_active(), "same-hand 2-key nested must be TAP even with tor");
    CHECK(mock_event_count == 8, "expected ro + ka (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ro");
    expect_romaji_at(4, "ka");

    TEST_END();
}

/* ── E2E 5: Non-Chordis partner, Layer-Tap (&mo), key repeat ─ */
static void test_e2e_non_chordis_layer_tap_and_repeat(void) {
    TEST_BEGIN("E2E HT: non-Chordis ENTER, Layer-Tap &mo 4, and key-repeat hold");
    e2e_setup_keymap();

    /* 5a. HT(LGUI)↓ -> &trans(&kp ENTER)↓ -> ENTER↑ => LGUI + ENTER */
    e2e_press(POS_A, 0);
    e2e_press(POS_ENTER, 20);
    e2e_release(POS_ENTER, 50);
    CHECK(chordis_is_hold_active(), "LGUI activated");
    CHECK(mock_event_count == 3, "LGUI + ENTER down/up, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LGUI, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", ENTER, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", ENTER, 0);
    e2e_release(POS_A, 80);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LGUI, CHORDIS_TEST_LAYER);

    /* 5b. HT(&mo 4)↓ -> H(pos 20)↓ -> H↑ => layer 4 activated, emits N1 (NOT base H!) */
    mock_event_count = 0;
    e2e_press(POS_G_MO, 300);
    e2e_press(POS_H, 320);
    e2e_release(POS_H, 350);
    CHECK(zmk_keymap_layer_active(4), "layer 4 activated by &mo 4");
    CHECK(mock_event_count == 3, "mo 4 + layer-4 N1 down/up, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "mo", 4, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", N1, 4);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", N1, 4);
    e2e_release(POS_G_MO, 390);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "mo", 4, CHORDIS_TEST_LAYER);
    CHECK(!zmk_keymap_layer_active(4), "layer 4 deactivated on release");

    /* 5c. Key repeat: F(LCTRL)↓ -> I↓ held past tapping-term -> I stays pressed until physical I↑ */
    mock_event_count = 0;
    e2e_press(POS_F, 600);
    e2e_press(POS_I, 630);
    mock_advance_time(879);
    CHECK(mock_event_count == 0, "still undecided before tt=280");
    mock_advance_time(880);
    CHECK(chordis_is_hold_active(), "F resolved HOLD at tt=280");
    CHECK(mock_event_count == 2, "LCTRL press + I press (still held!), got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", I, 0);
    e2e_release(POS_I, 1000);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", I, 0);
    e2e_release(POS_F, 1050);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── E2E 6: Thumb key coexistence ──────────────────────────── */
static void test_e2e_thumb_coexistence(void) {
    TEST_BEGIN("E2E thumb: after timeout -> Mod+Space, outside/inside trigger within timeout");
    e2e_setup_keymap();

    /* 6a. After timeout-ms (100ms): F(LCTRL)↓(0) -> Thumb_R↓(120) -> Thumb_R↑(150) => immediate LCTRL+SPACE */
    e2e_press(POS_F, 0);
    e2e_press(POS_THUMB_R, 120);
    e2e_release(POS_THUMB_R, 150);
    CHECK(chordis_is_hold_active(), "thumb after timeout-ms triggers immediate HOLD");
    CHECK(mock_event_count == 3, "LCTRL + SPACE down/up, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", SPACE, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", SPACE, 0);
    e2e_release(POS_F, 180);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    /* 6b. Within timeout-ms, thumb OUTSIDE trigger set (POS_THUMB_L): immediate Postfix "ga" */
    mock_event_count = 0;
    e2e_press(POS_A, 400);
    e2e_press(POS_THUMB_L, 440);
    e2e_release(POS_THUMB_L, 470);
    CHECK(!chordis_is_hold_active(), "thumb outside trigger set forces Postfix TAP");
    CHECK(mock_event_count == 4, "expected Postfix ga, got %d", mock_event_count);
    expect_romaji_at(0, "ga");
    e2e_release(POS_A, 500);

    /* 6c. Within timeout-ms, thumb INSIDE trigger set (POS_THUMB_R): F↑ first -> Postfix "za" */
    mock_event_count = 0;
    e2e_press(POS_F, 700);
    e2e_press(POS_THUMB_R, 740);
    e2e_release(POS_F, 760);
    e2e_release(POS_THUMB_R, 790);
    CHECK(!chordis_is_hold_active(), "F↑ before Thumb_R↑ -> Postfix TAP");
    CHECK(mock_event_count == 4, "expected Postfix za, got %d", mock_event_count);
    expect_romaji_at(0, "za");

    /* 6d. Within timeout-ms, thumb INSIDE trigger set: Thumb_R↑ first, F↑ within 45ms -> Postfix "za" */
    mock_event_count = 0;
    e2e_press(POS_F, 1000);
    e2e_press(POS_THUMB_R, 1040);
    e2e_release(POS_THUMB_R, 1070); /* enters 45ms grace until 1115 */
    CHECK(mock_event_count == 0, "waiting thumb-conflict grace");
    e2e_release(POS_F, 1095); /* within 45ms grace -> Postfix "za" */
    CHECK(!chordis_is_hold_active(), "F↑ within grace -> Postfix TAP");
    CHECK(mock_event_count == 4, "expected Postfix za, got %d", mock_event_count);
    expect_romaji_at(0, "za");

    /* 6e. Within timeout-ms, thumb INSIDE trigger set: Thumb_R↑ first, F held past 45ms -> LCTRL+SPACE */
    mock_event_count = 0;
    e2e_press(POS_F, 1300);
    e2e_press(POS_THUMB_R, 1340);
    e2e_release(POS_THUMB_R, 1370); /* grace until 1415 < tt 1580 */
    mock_advance_time(1414);
    CHECK(mock_event_count == 0, "still in grace");
    mock_advance_time(1415);
    CHECK(chordis_is_hold_active(), "grace expiry -> LCTRL + SPACE");
    CHECK(mock_event_count == 3, "LCTRL + SPACE down/up, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LCTRL, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", SPACE, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", SPACE, 0);
    e2e_release(POS_F, 1460);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LCTRL, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── E2E 7: External key auto-flush across &trans ──────────── */
static void test_e2e_external_key_auto_flush(void) {
    TEST_BEGIN("E2E external key: &trans -> kp/&lt flushes CHAR_WAIT, preserves TRK_HOLD");
    e2e_setup_keymap();

    /* 7a. CHAR_WAIT + &trans -> &kp ENTER flushes "ka" BEFORE ENTER press */
    e2e_press(POS_W, 10);
    e2e_release(POS_W, 30);
    CHECK(mock_event_count == 0, "ka still waiting in CHAR_WAIT");
    e2e_press(POS_ENTER, 50);
    CHECK(mock_event_count == 5, "ka (4) flushed before ENTER press (1), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "kp", ENTER, 0);
    e2e_release(POS_ENTER, 70);
    expect_binding_at(5, MOCK_EVT_BINDING_RELEASE, "kp", ENTER, 0);

    /* 7b. CHAR_WAIT + &trans -> &lt 4 flushes "ka" BEFORE &lt press */
    mock_event_count = 0;
    e2e_press(POS_W, 200);
    e2e_press(POS_LT_EXT, 220);
    CHECK(mock_event_count == 5, "ka (4) flushed before lt press (1), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_binding_at(4, MOCK_EVT_BINDING_PRESS, "lt", 4, 0);
    e2e_release(POS_LT_EXT, 240);
    e2e_release(POS_W, 250);

    /* 7c. TRK_HOLD + &trans -> &kp ENTER does NOT flush/release LGUI */
    mock_event_count = 0;
    e2e_press(POS_A, 400);
    mock_advance_time(600);
    CHECK(chordis_is_hold_active(), "LGUI held");
    e2e_press(POS_ENTER, 620);
    CHECK(chordis_is_hold_active(), "external key under TRK_HOLD must NOT release hold");
    CHECK(mock_event_count == 2, "LGUI press + ENTER press, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LGUI, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", ENTER, 0);
    e2e_release(POS_ENTER, 640);
    e2e_release(POS_A, 660);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", ENTER, 0);
    expect_binding_at(3, MOCK_EVT_BINDING_RELEASE, "kp", LGUI, CHORDIS_TEST_LAYER);

    TEST_END();
}

/* ── E2E 8: Press-based require-prior-idle & quick-tap ─────── */
static void test_e2e_prior_idle_and_quick_tap_press_based(void) {
    TEST_BEGIN("E2E timing: press-based prior-idle, Cmd+C->Cmd+V hold, quick-tap");
    e2e_setup_keymap();

    /* 8a. Plain char press at t=10 -> HT(prior_idle=120, qt=150) at t=80 -> forced TAP */
    e2e_press(POS_W, 10);
    e2e_release(POS_W, 30);
    e2e_press(POS_H_QT_PI, 80); /* 70ms < 120ms prior-idle -> TAP */
    mock_advance_time(300);
    CHECK(!chordis_is_hold_active(), "prior-idle forced TAP");
    CHECK(mock_event_count == 8, "ka + ha (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_romaji_at(4, "ha");
    e2e_release(POS_H_QT_PI, 320);

    /* 8b. Confirmed HOLD (Cmd+I) followed immediately by Cmd+K:
     * Neither quick-tap nor prior-idle blocks consecutive shortcuts! */
    mock_event_count = 0;
    e2e_press(POS_H_QT_PI, 600); /* 520ms after last tap -> HOLD allowed */
    e2e_press(POS_I, 620);
    e2e_release(POS_I, 650); /* balanced HOLD -> LGUI + I (I updates last_tapped to 620) */
    CHECK(chordis_is_hold_active(), "first Cmd+I active");
    e2e_release(POS_H_QT_PI, 750); /* release LGUI at 750 (130ms after I press at 620!) */
    CHECK(!chordis_is_hold_active(), "first LGUI released");

    /* Immediately re-press same HT key at 760 (10ms after release, 140ms > 120ms prior-idle):
     * HOLD release did NOT record quick-tap, so Cmd+K works! */
    mock_event_count = 0;
    e2e_press(POS_H_QT_PI, 760);
    e2e_press(POS_K, 780);
    e2e_release(POS_K, 810);
    CHECK(chordis_is_hold_active(), "second Cmd+K must NOT be blocked by quick-tap");
    CHECK(mock_event_count == 3, "LGUI + K down/up, got %d", mock_event_count);
    expect_binding_at(0, MOCK_EVT_BINDING_PRESS, "kp", LGUI, CHORDIS_TEST_LAYER);
    expect_binding_at(1, MOCK_EVT_BINDING_PRESS, "kp", K, 0);
    expect_binding_at(2, MOCK_EVT_BINDING_RELEASE, "kp", K, 0);
    e2e_release(POS_H_QT_PI, 840);

    /* 8c. Same HT key TAP followed by re-press within quick-tap-ms (150ms) -> forced TAP */
    mock_event_count = 0;
    e2e_press(POS_H_QT_PI, 1200);
    e2e_release(POS_H_QT_PI, 1230); /* TAP, last_tapped = {POS_H_QT_PI, 1200} */
    e2e_press(POS_H_QT_PI, 1340); /* 140ms: >= prior_idle(120), < quick_tap(150) -> forced TAP! */
    mock_advance_time(1600);
    CHECK(!chordis_is_hold_active(), "quick-tap forced TAP on consecutive same key");
    CHECK(mock_event_count == 8, "ha + ha (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ha");
    expect_romaji_at(4, "ha");
    e2e_release(POS_H_QT_PI, 1620);

    /* 8d. Intervening different key clears quick-tap (140ms > prior_idle=120, < qt=150) */
    mock_event_count = 0;
    e2e_press(POS_H_QT_PI, 2000);
    e2e_release(POS_H_QT_PI, 2010);
    e2e_press(POS_W, 2015);
    e2e_release(POS_W, 2025); /* last_tapped now POS_W @ 2015 */
    e2e_press(POS_H_QT_PI, 2145); /* 130ms after W (>= 120 prior-idle), 145ms after H (< 150 qt) */
    mock_advance_time(2350);
    CHECK(chordis_is_hold_active(), "intervening key clears quick-tap -> HOLD allowed");
    e2e_release(POS_H_QT_PI, 2360);

    TEST_END();
}

/* ── E2E 9: Edge cases (buffer full, flush/cancel, prior release) ─ */
static void test_e2e_edge_cases_buffer_full_flush_and_prior_release(void) {
    TEST_BEGIN("E2E edge cases: capture overflow, flush/cancel, prior-key release");
    e2e_setup_keymap();

    /* 9a. Release of a key pressed BEFORE undecided_ht (!have_captured_keydown)
     * must NOT trigger HT_OTHER_KEY_UP or resolve balanced HT to HOLD! */
    e2e_press(POS_I, 10); /* pressed BEFORE A */
    e2e_press(POS_A, 30); /* A becomes undecided_ht */
    e2e_release(POS_I, 50); /* release of pre-existing key -> must NOT trigger A HOLD */
    CHECK(!chordis_is_hold_active(), "pre-existing key release must not trigger HOLD");
    e2e_release(POS_A, 70);
    mock_advance_time(200);
    CHECK(!chordis_is_hold_active(), "A resolved as TAP");
    CHECK(mock_event_count == 8, "ka + ro (8 events), got %d", mock_event_count);
    expect_romaji_at(0, "ka");
    expect_romaji_at(4, "ro");

    /* 9b. Capture buffer full (> CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS=8):
     * Press tap-preferred S (which stays undecided on presses/releases < tt),
     * send 5 full taps (10 events > 8 cap) -> 9th event forces S to TAP and
     * replays all buffered events cleanly without losing or sticking any key! */
    mock_event_count = 0;
    e2e_press(POS_S, 400);
    for (int i = 0; i < 5; i++) {
        e2e_press(POS_I, 410 + i * 10);
        e2e_release(POS_I, 415 + i * 10);
    }
    e2e_release(POS_S, 480);
    mock_advance_time(700);
    CHECK(!chordis_is_hold_active(), "overflow forced safe TAP");
    /* Expected: 1x "ta" + 5x "ka" = 12 chars = 24 keycode events */
    CHECK(mock_event_count == 24, "expected ta + 5*ka (24 events, zero dropped), got %d",
          mock_event_count);
    expect_romaji_at(0, "takakakakaka");

    /* 9c. Flush while undecided_ht has captured events: commits S as TAP and replays captured */
    mock_event_count = 0;
    e2e_press(POS_S, 1000);
    e2e_press(POS_I, 1020);
    e2e_release(POS_I, 1030);
    CHECK(mock_event_count == 0, "captured before flush");
    CHECK(chordis_engine_flush(1040) == 0, "flush succeeds");
    e2e_release(POS_S, 1050);
    mock_advance_time(1200);
    CHECK(!chordis_is_hold_active(), "flush resolved S as TAP");
    CHECK(mock_event_count == 8, "expected ta + ka after flush replay, got %d", mock_event_count);
    expect_romaji_at(0, "ta");
    expect_romaji_at(4, "ka");

    /* 9d. Cancel while undecided_ht has captured events: emits nothing, leaves clean state */
    mock_event_count = 0;
    e2e_press(POS_S, 1500);
    e2e_press(POS_I, 1520);
    chordis_engine_cancel(1530);
    e2e_release(POS_I, 1540);
    e2e_release(POS_S, 1550);
    mock_advance_time(1800);
    CHECK(mock_event_count == 0, "cancel emits nothing and clears captured events, got %d",
          mock_event_count);
    /* Subsequent input works cleanly */
    e2e_press(POS_W, 1900);
    e2e_release(POS_W, 1920);
    mock_advance_time(2050);
    CHECK(mock_event_count == 4, "normal input recovers after cancel");
    expect_romaji_at(0, "ka");

    /* 9e. binding_release_pending during undecided_ht: input suppressed until retry clears */
    mock_event_count = 0;
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = X };
    struct zmk_behavior_binding_event sev = { .position = 45, .timestamp = 2200 };
    mock_binding_release_error = -EAGAIN;
    CHECK(chordis_binding_release_or_defer(&stuck, sev) == -EAGAIN, "arm release retry");
    e2e_press(POS_A, 2205); /* suppressed while release pending */
    e2e_release(POS_A, 2208);
    CHECK(mock_event_count == 0, "no output while binding release pending");
    mock_binding_release_error = 0;
    mock_advance_time(2220); /* retry succeeds */
    CHECK(!chordis_binding_release_pending(), "retry cleared");
    mock_event_count = 0;
    e2e_press(POS_A, 2300);
    e2e_press(POS_I, 2320);
    e2e_release(POS_I, 2350);
    CHECK(chordis_is_hold_active(), "HT works cleanly after release-retry recovery");
    e2e_release(POS_A, 2380);

    TEST_END();
}

static void test_cdis_layer_and_dt_profiles(void) {
    TEST_BEGIN("adapter layer & profiles: &cdis_layer toggle/enable/disable and DT endpoint profiles");
    chordis_sources_set_active_endpoint_slot(CDIS_EP_SLOT_USB);
    chordis_slot_reset_suppress_layer(CDIS_EP_SLOT_USB);
    chordis_slot_reset_suppress_layer(CDIS_EP_SLOT_BLE(1));
    chordis_slot_reset_suppress_layer(CDIS_EP_SLOT_BLE(2));
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());

    /* 1. USB (default top-level profile): &cdis_src 1 -> layer 2 + LANG1 */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) == ZMK_BEHAVIOR_OPAQUE,
          "USB cdis_src 1");
    CHECK(chordis_engine_get_active_layer() == 2 && (mock_active_layers_mask & (1u << 2)) != 0,
          "USB layer 2 active");
    expect_keycode_tap_at(0, LANG1, "USB LANG1");

    /* 2. &cdis_layer DISABLE closes layer 2, emits NO keycode, preserves source_id=1 */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_DISABLE, 41, 2, 20, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_layer DISABLE");
    CHECK(chordis_engine_get_active_layer() == -1 && (mock_active_layers_mask & (1u << 2)) == 0,
          "layer 2 deactivated on DISABLE");
    CHECK(chordis_engine_is_layer_suppressed(), "engine layer_suppressed=true");
    CHECK(chordis_get_current_source_id() == 1, "current_source_id preserved as 1");
    CHECK(mock_event_count == 0, "cdis_layer emits no OS keycode");

    /* 3. &cdis_src 1 while disabled emits LANG1 without opening layer 2 */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 30, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_src 1 while disabled");
    CHECK(chordis_engine_get_active_layer() == -1, "layer stays closed while disabled");
    expect_keycode_tap_at(0, LANG1, "LANG1 still tapped");

    /* 4. &cdis_layer ENABLE restores layer 2 for current_source_id=1 without keycode */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_ENABLE, 41, 0, 40, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_layer ENABLE");
    CHECK(!chordis_engine_is_layer_suppressed(), "engine layer_suppressed=false");
    CHECK(chordis_engine_get_active_layer() == 2 && (mock_active_layers_mask & (1u << 2)) != 0,
          "layer 2 restored on ENABLE");
    CHECK(mock_event_count == 0, "ENABLE emits no OS keycode");

    /* 5. &cdis_layer TOGGLE while pt_word active -> silently clears pt_word and closes layer */
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, 2, 50, true) == ZMK_BEHAVIOR_OPAQUE,
          "pt_word activate");
    CHECK(chordis_is_pt_word_active(), "pt_word active");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_TOGGLE, 41, 2, 60, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_layer TOGGLE");
    CHECK(!chordis_is_pt_word_active(), "pt_word silently cleared");
    CHECK(chordis_engine_is_layer_suppressed() && chordis_engine_get_active_layer() == -1,
          "TOGGLE disabled layer");
    CHECK(mock_event_count == 0, "no restore keycode on silent pt_word clear");

    /* 6. Guard: binding release pending defers &cdis_layer with -EAGAIN */
    struct zmk_behavior_binding stuck = { .behavior_dev = "kp", .param1 = X };
    struct zmk_behavior_binding_event sev = { .position = 45, .timestamp = 70 };
    mock_binding_release_error = -EAGAIN;
    CHECK(chordis_binding_release_or_defer(&stuck, sev) == -EAGAIN, "arm release retry");
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_ENABLE, 41, 0, 75, true) == -EAGAIN,
          "cdis_layer returns -EAGAIN during release retry");
    CHECK(chordis_engine_is_layer_suppressed(), "suppress state unchanged on -EAGAIN");
    mock_binding_release_error = 0;
    mock_advance_time(90);

    /* 7. DT profile BLE#1 (prof_win): layer 3 + LC(E)/LC(J), pt_word inherits profile keycodes */
    chordis_sources_set_active_endpoint_slot(CDIS_EP_SLOT_BLE(1));
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 100, true) == ZMK_BEHAVIOR_OPAQUE,
          "BLE#1 cdis_src 1");
    CHECK(chordis_engine_get_active_layer() == 3 && (mock_active_layers_mask & (1u << 3)) != 0,
          "BLE#1 activates prof_win layer 3");
    expect_keycode_tap_at(0, LC(J), "BLE#1 emits prof_win keycode LC(J)");

    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, 3, 110, true) == ZMK_BEHAVIOR_OPAQUE,
          "BLE#1 pt_word activate");
    expect_keycode_tap_at(0, LC(E), "BLE#1 pt_word activation emits prof_win source-0 LC(E)");
    mock_event_count = 0;
    /* Non-continuing key SPACE ends pt_word and emits restore LC(J) */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 120);
    CHECK(!chordis_is_pt_word_active(), "BLE#1 pt_word ended");
    expect_keycode_tap_at(0, LC(J), "BLE#1 pt_word restore emits prof_win LC(J)");

    /* 8. DT profile BLE#2 (prof_ipad): suppress-layer-default = true */
    chordis_engine_sync_switch_layer(0, 130);
    chordis_sources_set_active_endpoint_slot(CDIS_EP_SLOT_BLE(2));
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());
    CHECK(chordis_engine_is_layer_suppressed(), "BLE#2 starts suppressed via DTS suppress-layer-default");
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 140, true) == ZMK_BEHAVIOR_OPAQUE,
          "BLE#2 cdis_src 1 while default-suppressed");
    CHECK(chordis_engine_get_active_layer() == -1, "BLE#2 stays on default layer");
    expect_keycode_tap_at(0, LANG1, "BLE#2 still taps LANG1");

    /* User enables layer on BLE#2 with &cdis_layer ENABLE -> opens layer 2 */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_ENABLE, 41, 0, 150, true) == ZMK_BEHAVIOR_OPAQUE,
          "BLE#2 cdis_layer ENABLE");
    CHECK(!chordis_engine_is_layer_suppressed() && chordis_engine_get_active_layer() == 2,
          "BLE#2 layer 2 activated after ENABLE");
    CHECK(mock_event_count == 0, "no OS keycode on BLE#2 ENABLE");

    /* Restore USB slot for cleanliness */
    chordis_engine_sync_switch_layer(0, 160);
    chordis_sources_set_active_endpoint_slot(CDIS_EP_SLOT_USB);
    chordis_slot_reset_suppress_layer(CDIS_EP_SLOT_USB);
    chordis_slot_reset_suppress_layer(CDIS_EP_SLOT_BLE(2));
    TEST_END();
}

/* ── 13. DT combo-set & multi-layout coexistence (layer 2 vs layer 3) ── */
static void test_dt_multi_layout_and_deferred_thumb_switch(void) {
    TEST_BEGIN("DT multi-layout: layer 2 continuous+cset_0 vs layer 3 oneshot+no-combos + deferred thumb");

    uint32_t k_no[CHORDIS_KANA_SLOTS] = { KANA_NO, KANA_MI, KANA_MU, KANA_NONE, KANA_NONE };
    uint32_t k_mo[CHORDIS_KANA_SLOTS] = { KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_he[CHORDIS_KANA_SLOTS] = { KANA_HE, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ho[CHORDIS_KANA_SLOTS] = { KANA_HO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };

    /* 1. Activate layer 2 via &cdis_src 1 (DT lay_0: continuous + cset_0). */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 0, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_src 1 activates layer 2");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER,
          "active layer is 2");
    mock_event_count = 0;

    /* cset_0 (NO + MO -> ME) fires on layer 2. */
    struct zmk_behavior_binding_event p1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 10 };
    struct zmk_behavior_binding_event p2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 20 };
    struct zmk_behavior_binding_event r2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 35 };
    struct zmk_behavior_binding_event r1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 45 };
    chordis_on_char_pressed(k_no, p1, NULL);
    chordis_on_char_pressed(k_mo, p2, NULL);
    chordis_on_char_released(r2);
    chordis_on_char_released(r1);
    expect_romaji_at(0, "me");

    /* cset_1 (HE + HO -> PO) is NOT enabled on layer 2 -> emits he + ho. */
    mock_event_count = 0;
    struct zmk_behavior_binding_event q1 = { .layer = CHORDIS_TEST_LAYER, .position = 12, .timestamp = 100 };
    struct zmk_behavior_binding_event q2 = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 110 };
    struct zmk_behavior_binding_event qr2 = { .layer = CHORDIS_TEST_LAYER, .position = 13, .timestamp = 125 };
    struct zmk_behavior_binding_event qr1 = { .layer = CHORDIS_TEST_LAYER, .position = 12, .timestamp = 135 };
    chordis_on_char_pressed(k_he, q1, NULL);
    chordis_on_char_pressed(k_ho, q2, NULL);
    chordis_on_char_released(qr2);
    chordis_on_char_released(qr1);
    mock_advance_time(250);
    CHECK(mock_event_count == 8, "cset_1 disabled on layer 2 -> heho, got %d", mock_event_count);
    expect_romaji_at(0, "heho");

    /* 2. Switch to layer 3 via &cdis_src 3 (DT lay_1: oneshot, no combos, timeout=60, tt=140). */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_src", 3, 40, 0, 300, true) == ZMK_BEHAVIOR_OPAQUE,
          "cdis_src 3 activates layer 3");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "active layer is 3");
    mock_event_count = 0;

    /* On layer 3, cset_0 (NO + MO) does NOT fire; NO is a plain char and accepts
     * postfix thumb after release within 60ms timeout. */
    struct zmk_behavior_binding_event l3_p = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 350 };
    struct zmk_behavior_binding_event l3_r = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 365 };
    chordis_on_char_pressed(k_no, l3_p, NULL);
    chordis_on_char_released(l3_r);
    CHECK(mock_event_count == 0, "layer 3 NO not a combo candidate; waits for postfix");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER_ALT, 390, true) ==
          ZMK_BEHAVIOR_OPAQUE, "layer 3 postfix thumb press");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER_ALT, 410, false) ==
          ZMK_BEHAVIOR_OPAQUE, "layer 3 postfix thumb release");
    expect_romaji_at(0, "mi");

    /* Layer 3 timeout-ms=60 expires at +60ms (unlike global 100ms). */
    mock_event_count = 0;
    struct zmk_behavior_binding_event t_p = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 500 };
    struct zmk_behavior_binding_event t_r = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 510 };
    chordis_on_char_pressed(k_no, t_p, NULL);
    chordis_on_char_released(t_r);
    mock_advance_time(565);
    CHECK(mock_event_count == 4, "layer 3 timeout=60 committed 'no' by +65ms");
    expect_romaji_at(0, "no");

    /* 3. Deferred layer 2 -> layer 3 switch completed synchronously on thumb press:
     * behavior_cdis_thumb.c must handle destination chord thumb inline (layer 3 side=right). */
    mock_event_count = 0;
    mock_active_layers_mask = 1u | (1u << CHORDIS_TEST_LAYER);
    chordis_set_active_layer(CHORDIS_TEST_LAYER);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER, 30, "cdis_thumb_l", SPACE);
    mock_set_layer_keymap_binding(CHORDIS_TEST_LAYER_ALT, 30, "cdis_thumb_r", SPACE);
    mock_explicit_mods = MOD_LCTL;
    CHECK(chordis_engine_sync_switch_layer(CHORDIS_TEST_LAYER_ALT, 700) == 0,
          "host-sync defers layer 2 -> 3 while LCTRL held");
    CHECK(chordis_engine_is_pending_off(), "deferred layer 2 -> 3 is armed");

    mock_explicit_mods = 0;
    /* Stale layer 2 binding cdis_thumb_l invoked at pos=30 completes transition to layer 3
     * and runs layer 3's cdis_thumb_r (side=right) inline! */
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 720, true) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb press completes deferred 2->3 inline");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "active layer transitioned to 3 on thumb press");
    struct zmk_behavior_binding_event cp = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 735 };
    struct zmk_behavior_binding_event cr = { .layer = CHORDIS_TEST_LAYER_ALT, .position = 10, .timestamp = 750 };
    chordis_on_char_pressed(k_no, cp, NULL);
    chordis_on_char_released(cr);
    /* Layer 3's thumb at pos 30 is cdis_thumb_r (shift1 -> KANA_MU = "mu")! */
    CHECK(mock_event_count == 4, "inline layer 3 right-thumb shifted NO -> mu, got %d",
          mock_event_count);
    expect_romaji_at(0, "mu");
    CHECK(invoke_behavior("cdis_thumb_l", SPACE, 30, CHORDIS_TEST_LAYER, 765, false) ==
          ZMK_BEHAVIOR_OPAQUE, "thumb release after inline deferred switch");

    TEST_END();
}

static int adapter_state_event_count;
static struct chordis_state adapter_state_event_last;
static uint16_t adapter_state_event_last_changed;

static void adapter_state_event_recorder(const struct chordis_state *state,
                                         uint16_t changed) {
    adapter_state_event_count++;
    adapter_state_event_last = *state;
    adapter_state_event_last_changed = changed;
}

static void test_adapter_state_events_standalone_and_pt_word(void) {
    TEST_BEGIN("adapter state events: standalone &cdis_src, &cdis_layer, &cdis_pt_word, auto-off");

    /* Simulate CONFIG_ZMK_CHORDIS_HOST_SYNC=n by clearing all host_sync hooks. */
    chordis_register_local_source_change_cb(NULL);
    chordis_register_local_src_pressed_cb(NULL);
    chordis_register_local_layer_change_cb(NULL);
    chordis_state_set_active_helper_known(false);
    chordis_state_seed();

    adapter_state_event_count = 0;
    chordis_state_register_event_cb_for_test(adapter_state_event_recorder);

    /* 1. &cdis_src 1 -> source_id=1, active_layer=2, ime_on=true, helper_known=false */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 press");
    CHECK(adapter_state_event_count == 1 &&
              adapter_state_event_last.source_id == 1 &&
              adapter_state_event_last.active_layer == CHORDIS_TEST_LAYER &&
              adapter_state_event_last.ime_on &&
              !adapter_state_event_last.layer_suppressed &&
              !adapter_state_event_last.helper_known &&
              !adapter_state_event_last.pt_word &&
              adapter_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID | CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "cdis_src 1 raises SOURCE_ID | ACTIVE_LAYER");

    /* 2. &cdis_pt_word activate -> PT_WORD only */
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word activate");
    CHECK(adapter_state_event_count == 2 &&
              adapter_state_event_last.pt_word &&
              adapter_state_event_last_changed == CHORDIS_STATE_CHANGED_PT_WORD,
          "pt_word activate raises PT_WORD");

    /* 3. Replacing with another pt_word instance must not flicker pt_word false->true */
    CHECK(invoke_behavior("cdis_pt_word_strict", 0, 43, CHORDIS_TEST_LAYER, 25, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word replace");
    CHECK(adapter_state_event_count == 2, "pt_word replacement does not flicker state_changed");

    /* 4. Non-continuation key (SPACE) deactivates pt_word -> PT_WORD=false */
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 30);
    CHECK(adapter_state_event_count == 3 &&
              !adapter_state_event_last.pt_word &&
              adapter_state_event_last_changed == CHORDIS_STATE_CHANGED_PT_WORD,
          "pt_word deactivate raises PT_WORD=false");

    /* 5. pt_word active + &cdis_src 0 -> single coalesced event (SOURCE_ID | ACTIVE_LAYER | PT_WORD) */
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 40, true) ==
          ZMK_BEHAVIOR_OPAQUE, "pt_word re-activate");
    CHECK(adapter_state_event_count == 4 && adapter_state_event_last.pt_word, "pt_word active");
    CHECK(invoke_behavior("cdis_src", 0, 40, CHORDIS_TEST_LAYER, 50, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 0 while pt_word active");
    CHECK(adapter_state_event_count == 5 &&
              adapter_state_event_last.source_id == 0 &&
              adapter_state_event_last.active_layer == 0 &&
              !adapter_state_event_last.ime_on &&
              !adapter_state_event_last.pt_word &&
              adapter_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_PT_WORD),
          "cdis_src 0 during pt_word coalesces SOURCE_ID | ACTIVE_LAYER | PT_WORD into 1 event");

    /* 6. &cdis_src 1 then &cdis_layer DISABLE / ENABLE */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 60, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 re-enable");
    CHECK(adapter_state_event_count == 6, "event 6 on cdis_src 1");
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_DISABLE, 44, CHORDIS_TEST_LAYER, 70, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_layer DISABLE");
    CHECK(adapter_state_event_count == 7 &&
              adapter_state_event_last.source_id == 1 &&
              adapter_state_event_last.active_layer == 0 &&
              adapter_state_event_last.layer_suppressed &&
              adapter_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER | CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED),
          "cdis_layer DISABLE raises ACTIVE_LAYER | LAYER_SUPPRESSED");

    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_ENABLE, 44, 0, 80, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_layer ENABLE");
    CHECK(adapter_state_event_count == 8 &&
              adapter_state_event_last.source_id == 1 &&
              adapter_state_event_last.active_layer == CHORDIS_TEST_LAYER &&
              !adapter_state_event_last.layer_suppressed &&
              adapter_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_ACTIVE_LAYER | CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED),
          "cdis_layer ENABLE restores layer and raises ACTIVE_LAYER | LAYER_SUPPRESSED");

    /* 7. Auto-off keycode listener: Cmd+Space arms pending_off (event 9), mod release completes (event 10) */
    mock_explicit_mods = MOD_LGUI;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_SPACEBAR, 0, true, 90);
    CHECK(adapter_state_event_count == 9 &&
              adapter_state_event_last.pending_off &&
              adapter_state_event_last_changed == CHORDIS_STATE_CHANGED_PENDING_OFF,
          "auto-off arm raises PENDING_OFF=true");
    mock_explicit_mods = 0;
    mock_dispatch_keycode_event(HID_USAGE_KEY, HID_USAGE_KEY_KEYBOARD_RIGHT_GUI, 0, false, 100);
    mock_advance_time(105);
    CHECK(adapter_state_event_count == 10 &&
              adapter_state_event_last.source_id == 0 &&
              adapter_state_event_last.active_layer == 0 &&
              !adapter_state_event_last.ime_on &&
              !adapter_state_event_last.pending_off &&
              adapter_state_event_last_changed ==
                  (CHORDIS_STATE_CHANGED_SOURCE_ID |
                   CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_PENDING_OFF),
          "auto-off completion raises SOURCE_ID | ACTIVE_LAYER | PENDING_OFF");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_adapter_cdis_profile_switching_and_state_events(void) {
    TEST_BEGIN("adapter profile: &cdis_prof direct/NEXT/PREV/RESET preserves suppress_layer");

    /* DT fixture has 3 profiles:
     *   idx 0: prof_win  (profile_id=0, label="Win NICOLA", BLE#1, src1 -> layer 3, key=LC(J))
     *   idx 1: prof_ipad (profile_id=5, label="iPad Default Mode", BLE#2, suppress_default=true, src1 -> layer 2)
     *   idx 2: top-level (profile_id=2, label="", fallback/USB default, src1 -> layer 2, key=LANG1) */
    chordis_register_local_source_change_cb(NULL);
    chordis_register_local_src_pressed_cb(NULL);
    chordis_register_local_layer_change_cb(NULL);
    chordis_register_local_profile_change_cb(NULL);
    chordis_state_set_active_helper_known(false);
    chordis_state_seed();

    adapter_state_event_count = 0;
    chordis_state_register_event_cb_for_test(adapter_state_event_recorder);

    struct chordis_state st;
    chordis_get_state(&st);
    CHECK(chordis_profile_count() == 3, "DT registered 3 profiles");
    CHECK(st.profile_id == 2 && st.endpoint == CDIS_EP_USB,
          "USB starts on fallback profile_id=2, got %u", st.profile_id);

    /* Activate source 1 on USB -> layer 2 (fallback profile) */
    CHECK(invoke_behavior("cdis_src", 1, 40, 0, 10, true) == ZMK_BEHAVIOR_OPAQUE, "cdis_src 1");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER, "layer 2 active");

    /* Direct switch on USB: &cdis_prof 0 (prof_win) -> transitions layer 2 -> layer 3, no OS keycode */
    mock_event_count = 0;
    CHECK(invoke_behavior("cdis_prof", 0, 45, CHORDIS_TEST_LAYER, 20, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_prof 0 press");
    CHECK(chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT,
          "prof_win remaps source 1 to layer 3");
    CHECK(mock_event_count == 0, "cdis_prof emits no IME keycodes");
    CHECK(adapter_state_event_last.profile_id == 0 &&
              adapter_state_event_last.active_layer == CHORDIS_TEST_LAYER_ALT &&
              (adapter_state_event_last_changed &
               (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER)) ==
                  (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER),
          "state event reports PROFILE | ACTIVE_LAYER");

    /* Verify &cdis_src 1 now uses prof_win's keycode LC(J) on USB! */
    CHECK(invoke_behavior("cdis_src", 1, 40, CHORDIS_TEST_LAYER_ALT, 25, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_src 1 under prof_win");
    expect_keycode_tap_at(0, LC(J), "LC(J) from prof_win");

    /* CDIS_PROF_NEXT: idx 0 (id=0) -> idx 1 (id=5, prof_ipad); keeps suppress_layer=false! */
    CHECK(invoke_behavior("cdis_prof", CDIS_PROF_NEXT, 45, CHORDIS_TEST_LAYER_ALT, 30, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_prof NEXT");
    chordis_get_state(&st);
    CHECK(st.profile_id == 5 && !st.layer_suppressed && st.active_layer == CHORDIS_TEST_LAYER,
          "prof_ipad keeps suppress_layer=false and activates layer 2");

    /* Disable chord layer via &cdis_layer, then CDIS_PROF_PREV -> keeps suppress_layer=true! */
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_DISABLE, 44, CHORDIS_TEST_LAYER, 40, true) ==
          ZMK_BEHAVIOR_OPAQUE, "disable layer");
    CHECK(invoke_behavior("cdis_prof", CDIS_PROF_PREV, 45, 0, 50, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_prof PREV while suppressed");
    chordis_get_state(&st);
    CHECK(st.profile_id == 0 && st.layer_suppressed && st.active_layer == 0,
          "profile switch preserves suppress_layer=true");

    /* CDIS_PROF_RESET restores USB default profile (id=2), still preserving suppress_layer=true */
    CHECK(invoke_behavior("cdis_prof", CDIS_PROF_RESET, 45, 0, 60, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_prof RESET");
    chordis_get_state(&st);
    CHECK(st.profile_id == 2 && !chordis_slot_is_profile_overridden(CDIS_EP_SLOT_USB) &&
              st.layer_suppressed,
          "RESET returns to USB default profile 2 while keeping suppress_layer=true");

    /* Re-enable layer -> restores layer 2; activate pt_word then &cdis_prof 0 silently clears pt_word */
    CHECK(invoke_behavior("cdis_layer", CDIS_LAYER_ENABLE, 44, 0, 70, true) ==
          ZMK_BEHAVIOR_OPAQUE, "re-enable layer");
    CHECK(invoke_behavior("cdis_pt_word", 0, 42, CHORDIS_TEST_LAYER, 80, true) ==
          ZMK_BEHAVIOR_OPAQUE, "activate pt_word");
    CHECK(invoke_behavior("cdis_prof", 0, 45, CHORDIS_TEST_LAYER, 90, true) ==
          ZMK_BEHAVIOR_OPAQUE, "cdis_prof 0 during pt_word");
    CHECK(!chordis_is_pt_word_active() &&
              chordis_engine_get_active_layer() == CHORDIS_TEST_LAYER_ALT &&
              (adapter_state_event_last_changed &
               (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                CHORDIS_STATE_CHANGED_PT_WORD)) ==
                  (CHORDIS_STATE_CHANGED_PROFILE | CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                   CHORDIS_STATE_CHANGED_PT_WORD),
          "cdis_prof during pt_word coalesces PROFILE | ACTIVE_LAYER | PT_WORD");

    chordis_state_register_event_cb_for_test(NULL);
    TEST_END();
}

static void test_dt_combo_set_priority_and_cancellation(void) {
    TEST_BEGIN("chordis_char_combo DT: combo-sets priority overrides and cancels shared entries");

    uint32_t k_no[CHORDIS_KANA_SLOTS] = { KANA_NO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_mo[CHORDIS_KANA_SLOTS] = { KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_te[CHORDIS_KANA_SLOTS] = { KANA_TE, KANA_RI, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_hd[CHORDIS_KANA_SLOTS] = { KANA_NA, KANA_KUTEN, KANA_NONE, KANA_NONE, KANA_HANDAKUTEN_R };
    uint32_t k_i[CHORDIS_KANA_SLOTS]  = { KANA_I, KANA_MO, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_nu[CHORDIS_KANA_SLOTS] = { KANA_NU, KANA_MA, KANA_NONE, KANA_NONE, KANA_NONE };
    uint32_t k_ne[CHORDIS_KANA_SLOTS] = { KANA_NE, KANA_TI, KANA_NONE, KANA_NONE, KANA_NONE };

    /* Switch to layer 4 (lay_2: combo-sets = <&cset_2 &cset_0>) */
    chordis_set_active_layer(4);
    mock_event_count = 0;

    /* 1. Overridden 2-key: cset_2 (MO+NO -> MA) beats cset_0 (NO+MO -> ME) despite higher set_id,
     *    and lay_2 sets combo-commit-mode = "on-press" so it emits IMMEDIATELY on the 2nd press. */
    struct zmk_behavior_binding_event e1 = { .layer = 4, .position = 10, .timestamp = 0 };
    struct zmk_behavior_binding_event e2 = { .layer = 4, .position = 11, .timestamp = 15 };
    struct zmk_behavior_binding_event e2r = { .layer = 4, .position = 11, .timestamp = 35 };
    struct zmk_behavior_binding_event e1r = { .layer = 4, .position = 10, .timestamp = 45 };
    chordis_on_char_pressed(k_no, e1, NULL);
    CHECK(mock_event_count == 0, "layer 4 first key buffers");
    chordis_on_char_pressed(k_mo, e2, NULL);
    CHECK(mock_event_count == 4, "layer 4 on-press combo emits ma before release, got %d",
          mock_event_count);
    expect_romaji_at(0, "ma");
    chordis_on_char_released(e2r);
    chordis_on_char_released(e1r);
    CHECK(mock_event_count == 4, "layer 4 releases after on-press commit emit nothing extra");

    /* 2. Cancelled 3-key: cset_2 (I+TE+HANDAKUTEN_R -> KANA_NONE) suppresses cset_0's TI2 */
    mock_event_count = 0;
    struct zmk_behavior_binding_event p1 = { .layer = 4, .position = 10, .timestamp = 100 };
    struct zmk_behavior_binding_event p2 = { .layer = 4, .position = 11, .timestamp = 115 };
    struct zmk_behavior_binding_event p3 = { .layer = 4, .position = 12, .timestamp = 130 };
    struct zmk_behavior_binding_event r3 = { .layer = 4, .position = 12, .timestamp = 150 };
    struct zmk_behavior_binding_event r2 = { .layer = 4, .position = 11, .timestamp = 160 };
    struct zmk_behavior_binding_event r1 = { .layer = 4, .position = 10, .timestamp = 170 };
    chordis_on_char_pressed(k_te, p1, NULL);
    chordis_on_char_pressed(k_hd, p2, NULL);
    CHECK(mock_event_count == 4, "cancelled 3-key flushes first key te immediately, got %d",
          mock_event_count);
    chordis_on_char_pressed(k_i, p3, NULL);
    chordis_on_char_released(r3);
    chordis_on_char_released(r2);
    chordis_on_char_released(r1);
    mock_advance_time(300);
    expect_romaji_at(0, "tenai");

    /* 3. Non-overridden combo from shared cset_0 (NU+NE -> &cdis_src 0) still works on layer 4 */
    mock_event_count = 0;
    struct zmk_behavior_binding_event fp = { .layer = 4, .position = 13, .timestamp = 400 };
    struct zmk_behavior_binding_event gp = { .layer = 4, .position = 14, .timestamp = 415 };
    struct zmk_behavior_binding_event gr = { .layer = 4, .position = 14, .timestamp = 435 };
    struct zmk_behavior_binding_event fr = { .layer = 4, .position = 13, .timestamp = 445 };
    chordis_on_char_pressed(k_nu, fp, NULL);
    chordis_on_char_pressed(k_ne, gp, NULL);
    chordis_on_char_released(gr);
    chordis_on_char_released(fr);
    CHECK(mock_event_count == 2 && mock_event_log[0].kind == MOCK_EVT_BINDING_PRESS &&
              strcmp(mock_event_log[0].behavior_dev, "cdis_src") == 0,
          "non-overridden cset_0 binding combo still fires on layer 4");

    /* 4. Switching back to layer 2 (lay_0: cset_0 only, on-release) waits for release and emits ME */
    chordis_set_active_layer(CHORDIS_TEST_LAYER);
    mock_event_count = 0;
    struct zmk_behavior_binding_event b1 = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 600 };
    struct zmk_behavior_binding_event b2 = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 615 };
    struct zmk_behavior_binding_event b2r = { .layer = CHORDIS_TEST_LAYER, .position = 11, .timestamp = 635 };
    struct zmk_behavior_binding_event b1r = { .layer = CHORDIS_TEST_LAYER, .position = 10, .timestamp = 645 };
    chordis_on_char_pressed(k_no, b1, NULL);
    chordis_on_char_pressed(k_mo, b2, NULL);
    CHECK(mock_event_count == 0, "layer 2 on-release holds combo until release, got %d",
          mock_event_count);
    chordis_on_char_released(b2r);
    chordis_on_char_released(b1r);
    CHECK(mock_event_count == 4, "layer 2 retains original me, got %d", mock_event_count);
    expect_romaji_at(0, "me");

    TEST_END();
}

int main(void) {
    test_cdis_char_normal_and_ht();
    test_cdis_char_passthrough_and_errors();
    test_cdis_pt_binding_table_capacity_and_reuse();
    test_cdis_thumb_normal_and_passthrough();
    test_cdis_source_switch_and_guards();
    test_cdis_layer_and_dt_profiles();
    test_cdis_deferred_layer_to_layer_switch();
    test_cdis_passthrough_and_boundary_only();
    test_cdis_passthrough_word_lifecycle_and_strict_mods();
    test_cdis_passthrough_hold_lifecycle();
    test_cdis_kana_behavior();
    test_external_passthrough_provider_abi();
    test_auto_off_keycode_listener();
    test_keycode_press_listener_prior_idle();
    test_dt_char_combo_2key_and_3key();
    test_dt_multi_layout_and_deferred_thumb_switch();
    test_dt_combo_set_priority_and_cancellation();
    test_adapter_state_events_standalone_and_pt_word();
    test_adapter_cdis_profile_switching_and_state_events();

    /* E2E Hold-Tap Redesign tests (full position_state_changed capture/replay) */
    test_e2e_ht_flavors_balanced_and_tap_preferred();
    test_e2e_naginata_combo_vs_hold_balanced();
    test_e2e_naginata_3key_chain_and_prior_plain();
    test_e2e_home_row_cross_hand_and_multimod();
    test_e2e_non_chordis_layer_tap_and_repeat();
    test_e2e_thumb_coexistence();
    test_e2e_external_key_auto_flush();
    test_e2e_prior_idle_and_quick_tap_press_based();
    test_e2e_edge_cases_buffer_full_flush_and_prior_release();

    fprintf(stderr, "\n=== Adapter test results: %d run, %d failed ===\n",
            tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
