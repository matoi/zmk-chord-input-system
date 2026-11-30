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
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/keys.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>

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
    chordis_engine_flush(0);
    struct zmk_behavior_binding_event ev = { .position = 0, .timestamp = 0 };
    chordis_on_thumb_released(CHORDIS_SHIFT_0, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_1, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_2, ev);
    chordis_on_thumb_released(CHORDIS_SHIFT_3, ev);
    chordis_engine_set_globals(200, 0, 30);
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

/* ── 1. behavior_cdis.c: normal char + hold-tap + HRKP ────── */
static void test_cdis_char_normal_and_ht(void) {
    TEST_BEGIN("adapter cdis: normal char, DT hold-tap, and HRKP");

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

    /* HRKP = {20, 21}: pressing pos 5 (not in HRKP) while holding cdis_ht
     * does not trigger balanced hold; pressing pos 20 (in HRKP) does. */
    mock_event_count = 0;
    mock_set_keymap_binding(20, "kp", A);
    CHECK(invoke_behavior("cdis_ht", 0, 10, CHORDIS_TEST_LAYER, 500, true) ==
          ZMK_BEHAVIOR_OPAQUE, "ht press 2");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 520, true) ==
          ZMK_BEHAVIOR_OPAQUE, "non-hrkp partner press");
    CHECK(invoke_behavior("cdis_plain", 0, 5, CHORDIS_TEST_LAYER, 540, false) ==
          ZMK_BEHAVIOR_OPAQUE, "non-hrkp partner release");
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

/* ── 11. chordis_position_listener: require-prior-idle-ms ─── */
static void test_position_release_listener_prior_idle(void) {
    TEST_BEGIN("listener position_release: gates HT require-prior-idle-ms");

    chordis_engine_set_require_prior_idle_global(100);

    /* Non-Chordis key released at t=50 */
    mock_dispatch_position_event(55, false, 50);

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

    /* Press again after >100ms idle (at t=600) -> hold activates at 780ms */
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
    TEST_BEGIN("chordis_char_combo DT: registers 2-key and kana-c 3-key combos");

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

    TEST_END();
}

int main(void) {
    test_cdis_char_normal_and_ht();
    test_cdis_char_passthrough_and_errors();
    test_cdis_pt_binding_table_capacity_and_reuse();
    test_cdis_thumb_normal_and_passthrough();
    test_cdis_source_switch_and_guards();
    test_cdis_deferred_layer_to_layer_switch();
    test_cdis_passthrough_and_boundary_only();
    test_cdis_passthrough_word_lifecycle_and_strict_mods();
    test_cdis_kana_behavior();
    test_external_passthrough_provider_abi();
    test_auto_off_keycode_listener();
    test_position_release_listener_prior_idle();
    test_dt_char_combo_2key_and_3key();

    fprintf(stderr, "\n=== Adapter test results: %d run, %d failed ===\n",
            tests_run, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
