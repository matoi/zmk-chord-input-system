/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA shared state machine — header.
 * Used by behavior_cdis.c (char keys), behavior_cdis_thumb.c (thumb keys),
 * and behavior_cdis_source.c (input source switch flush).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zmk/behavior.h>
#include <zmk-chordis/keys.h>

/* ── State machine states ─────────────────────────────────── */

enum chordis_state_id {
    CHORDIS_IDLE,
    CHORDIS_CHAR_WAIT,        /* char key buffered, waiting for thumb */
    CHORDIS_CHAR_THUMB_WAIT,  /* char+thumb buffered, waiting for 2nd char or release (5.4.2/5.5.2) */
    CHORDIS_THUMB_HELD,       /* thumb held, shift mode active */
    CHORDIS_THUMB_CHAR_WAIT,  /* thumb held + char buffered, waiting for combo partner */
};

enum chordis_thumb_side {
    CHORDIS_SHIFT_0 = 0,   /* e.g. left thumb */
    CHORDIS_SHIFT_1 = 1,   /* e.g. right thumb */
    CHORDIS_SHIFT_2 = 2,   /* e.g. grid shift key A */
    CHORDIS_SHIFT_3 = 3,   /* e.g. grid shift key B */
};

/* Backwards compat aliases */
#define CHORDIS_SIDE_LEFT  CHORDIS_SHIFT_0
#define CHORDIS_SIDE_RIGHT CHORDIS_SHIFT_1

/* Max number of shift types. kana arrays are CHORDIS_MAX_SHIFTS + 1 elements
 * (index 0 = unshifted, index 1..4 = shift 0..3). */
#define CHORDIS_MAX_SHIFTS 4
#define CHORDIS_KANA_SLOTS (CHORDIS_MAX_SHIFTS + 1)

/* ── Hold-tap flavor ──────────────────────────────────────── */

enum chordis_ht_flavor {
    CHORDIS_HT_FLAVOR_INHERIT = 0,
    CHORDIS_HT_FLAVOR_BALANCED = 1,
    CHORDIS_HT_FLAVOR_TAP_PREFERRED = 2,
    /* Future: CHORDIS_HT_FLAVOR_HOLD_PREFERRED,
     *         CHORDIS_HT_FLAVOR_TAP_UNLESS_INTERRUPTED */
};

/* ── Thumb shift mode ─────────────────────────────────────── */

enum chordis_thumb_shift_mode {
    CHORDIS_THUMB_SHIFT_CONTINUOUS = 0, /* SandS-style continuous shift (default) */
    CHORDIS_THUMB_SHIFT_ONESHOT = 1,    /* NICOLA-conformant one-shot shift + S5/Process B */
};

/* ── Binding classification for position listener ─────────── */

enum chordis_binding_kind {
    CHORDIS_BINDING_EXTERNAL = 0,
    CHORDIS_BINDING_CHAR = 1,
    CHORDIS_BINDING_THUMB = 2,
    CHORDIS_BINDING_OTHER_CHORDIS = 3,
};

struct device;
typedef const uint32_t *(*chordis_behavior_kana_fn_t)(const struct device *dev);

/**
 * Register a Chordis behavior driver API pointer so the position listener
 * can classify effective bindings across layers without hard-linking
 * optional behavior adapters. Safe to call multiple times (idempotent).
 */
void chordis_register_behavior_api(const void *api,
                                   enum chordis_binding_kind kind,
                                   chordis_behavior_kana_fn_t get_kana_fn);

/* ── Combo match mode ─────────────────────────────────────── */

enum chordis_combo_match_mode {
    CHORDIS_COMBO_MATCH_INHERIT = 0,          /* inherit layout/global default */
    CHORDIS_COMBO_MATCH_ANY_FACE = 1,         /* all 5 faces (default) */
    CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY = 2,   /* unshifted keys[0]+keys[0] only */
    CHORDIS_COMBO_MATCH_ACTIVE_FACE_ONLY = 3, /* keys[0]+keys[0] or shifted+shifted */
    CHORDIS_COMBO_MATCH_SHIFTED_ONLY = 4,     /* shifted only (priority 1..4) */
};

/* ── Combo commit mode ────────────────────────────────────── */

enum chordis_combo_commit_mode {
    CHORDIS_COMBO_COMMIT_ON_RELEASE = 0, /* wait for release / 3rd key / timeout (default) */
    CHORDIS_COMBO_COMMIT_ON_PRESS = 1,   /* eager commit on 2nd press when safe */
};

/* ── Configuration (global cdis_config and per-layout cdis_layout) ─ */

#define CHORDIS_MAX_COMBO_SETS 32
#define CHORDIS_MAX_LAYOUTS    8

struct chordis_timing_config {
    uint32_t timeout_ms;
    uint32_t combo_timeout_ms;
    uint32_t combo_max_gap_ms;
    uint32_t combo_sequential_ratio_threshold;
    uint32_t combo_sequential_min_overlap_ms;
    uint32_t sequential_ratio_threshold;
    uint32_t sequential_min_overlap_ms;
    enum chordis_thumb_shift_mode thumb_shift_mode;
    uint32_t thumb_watchdog_ms;
    enum chordis_combo_match_mode default_combo_match_mode;
    enum chordis_combo_commit_mode combo_commit_mode;
    /* Hold-tap defaults. Per-key chordis_hold_config fields with value 0 /
     * INHERIT inherit these (per-key -> layout -> global -> built-in). */
    enum chordis_ht_flavor default_ht_flavor;
    bool     default_hold_trigger_on_release;
    uint32_t default_tapping_term_ms;
    uint32_t default_quick_tap_ms;
    uint32_t default_require_prior_idle_ms;
    uint32_t hold_after_partner_release_ms;
};

struct chordis_layout_config {
    uint32_t layer_mask;            /* bit L = ZMK layer L (1..31) */
    uint32_t combo_set_mask;        /* bit S = combo set S (0..31); 0 disables combos */
    const uint8_t *combo_set_order; /* optional ordered set IDs (front = highest priority);
                                     * NULL falls back to ascending set_id from combo_set_mask */
    uint8_t  combo_set_count;       /* number of entries in combo_set_order */
    struct chordis_timing_config timing;
};

/* ── Hold-tap config (per char key, optional) ─────────────── */

struct chordis_hold_config {
    struct zmk_behavior_binding binding;     /* hold action, e.g. &kp LSHFT */
    enum chordis_ht_flavor flavor;           /* INHERIT / BALANCED / TAP_PREFERRED */
    uint32_t tapping_term_ms;                /* time to confirm hold */
    uint32_t quick_tap_ms;                   /* press-based repeat-typing protection */
    /* require-prior-idle-ms (press-based rolling-input protection).
     * 0 = inherit global (timing.default_require_prior_idle_ms),
     * 1 = explicitly disable per key. */
    uint32_t require_prior_idle_ms;
    /* Short grace period after a combo- or thumb-conflicting partner is
     * released before an undecided hold-tap commits to HOLD.
     * 0 = inherit global (timing.hold_after_partner_release_ms),
     * 1 = minimize (0 ms grace under balanced). */
    uint32_t hold_after_partner_release_ms;
    /* ZMK-compatible positional hold-tap trigger positions.
     * NULL or count == 0 disables the restriction. */
    const int32_t *hold_trigger_positions;
    uint32_t       hold_trigger_positions_count;
    /* Defer positional hold-tap decision until a captured key is released.
     * Effective value is hold_trigger_on_release || timing.default_hold_trigger_on_release. */
    bool           hold_trigger_on_release;
};

/* ── Public API ───────────────────────────────────────────── */

/**
 * Initialise the NICOLA engine.
 * Must be called once during module init (from any behavior init callback).
 * Safe to call multiple times (idempotent).
 */
void chordis_engine_init(void);

/**
 * Character key pressed.
 * @param kana  Array of CHORDIS_KANA_SLOTS kana codes
 *              [unshifted, shift0, shift1, shift2, shift3].
 *              Unused shift slots should be KANA_NONE.
 * @param event The binding event (position, timestamp, …).
 * @param hold  Optional hold-tap config; NULL = key has no hold action.
 */
void chordis_on_char_pressed(const uint32_t kana[CHORDIS_KANA_SLOTS],
                            struct zmk_behavior_binding_event event,
                            const struct chordis_hold_config *hold);

/**
 * Attempt to handle a hold-tap character key pressed while already in
 * modifier/hold passthrough (enabling same-hand multi-mod stacking and
 * opposite-hand HT shortcuts regardless of default-layer bindings).
 * Returns true if the engine accepted the key as an undecided passthrough-tap
 * hold-tap (so release must route to chordis_on_char_released); returns false
 * if hold was immediately suppressed and the caller should invoke the
 * default-layer binding directly.
 */
bool chordis_on_char_pressed_passthrough_ht(struct zmk_behavior_binding_event event,
                                            const struct chordis_hold_config *hold);

/**
 * Returns true if any tracker has a confirmed hold action active.
 * Used by behavior_cdis.c to short-circuit further char processing
 * (passthrough to base layer while a NICOLA-driven mod is held).
 */
bool chordis_is_hold_active(void);

/**
 * Character key released.  Usually a no-op (tap output already sent).
 */
void chordis_on_char_released(struct zmk_behavior_binding_event event);

/**
 * Thumb key pressed.
 * @param side  Which thumb (LEFT / RIGHT).
 * @param tap   The binding to invoke for a plain thumb-tap (e.g. &kp SPACE).
 * @param event The binding event.
 */
void chordis_on_thumb_pressed(enum chordis_thumb_side side,
                             const struct zmk_behavior_binding *tap,
                             struct zmk_behavior_binding_event event);

/**
 * Thumb key released.
 * @param side  Which thumb.
 * @param event The binding event.
 */
void chordis_on_thumb_released(enum chordis_thumb_side side,
                              struct zmk_behavior_binding_event event);

/**
 * Resume physical OFF processing after all deferred binding releases have
 * succeeded. Called by the shared release-retry service.
 */
void chordis_engine_resume_after_binding_release(void);

/**
 * Flush the state machine — output any buffered key as unshifted / thumb-tap,
 * cancel timers, and return to IDLE.
 * Called by &cdis_src before switching away from an active source layer.
 * @return 0 on success, or a negative error while a hold release is pending.
 */
int chordis_engine_flush(int64_t timestamp);

/**
 * Cancel pending chord-input characters and unused thumb state without
 * emitting kana or thumb tap output. Used for host-initiated mode OFF when
 * the host OS has already switched to alphanumeric mode.
 * @return 0 on success, -EAGAIN while a binding release retry is pending,
 *         or -EBUSY while a confirmed hold-tap action is active.
 */
int chordis_engine_cancel(int64_t timestamp);

/**
 * Commit the current chord-input episode before invoking an external binding
 * whose press may change modifier/layer interpretation. The external binding
 * must be invoked only after this function returns successfully.
 * @return 0 on success, or a negative error while a hold release is pending.
 */
int chordis_engine_commit_before_external_binding(int64_t timestamp);

/**
 * Output a single kana code as HID key events (tap: press+release).
 * Handles plain kana, shifted kana (small), dakuten, handakuten.
 * Can be called from any behavior (e.g. &cdis_kana for thumb tap kana output).
 */
void chordis_output_kana(uint32_t kana_code, int64_t timestamp);

/**
 * Set the active source layer number and clear any armed pending transition.
 * Called by &cdis_src when activating a non-default source layer.
 */
void chordis_set_active_layer(int layer);

/**
 * Clear the active source layer (set to -1) and clear any armed pending transition.
 * Called by &cdis_src when returning to the default layer.
 */
void chordis_clear_active_layer(void);

/**
 * Return the active Chord Input layer index, or -1 if inactive.
 */
int chordis_engine_get_active_layer(void);

/**
 * Return true if a deferred mode OFF (auto-off or host-sync) is armed.
 */
bool chordis_engine_is_pending_off(void);

/**
 * Clear any armed deferred mode OFF regardless of its cause.
 */
void chordis_clear_pending_off(void);

/**
 * Synchronously complete an armed pending layer transition if all modifiers,
 * holds, and binding release retries have cleared.
 * Called at the press entry of chord-input behaviors to eliminate the
 * workqueue race on the first key pressed right after modifier release.
 * @return -1 if no transition completed, 0 if deactivated back to the default
 *         layer, or > 0 for the newly activated non-default layer index.
 */
int chordis_engine_complete_pending_off_if_ready(int64_t timestamp);

/**
 * External host-sync layer switch (0 = default layer, > 0 = non-default source
 * layer). Never emits any IME keycode.
 * Ignored while &cdis_pt_word is active on a non-default layer. Deferred while
 * modifiers, holds, or binding release retries are active. Cancels pending
 * kana/thumb state without outputting when leaving an active non-default layer.
 */
int chordis_engine_sync_switch_layer(int target_layer, int64_t timestamp);

/**
 * Mirror the active host IME state and layer-suppression flag into the engine
 * so auto-off-keys and &cdis_src can consult them without acquiring host_sync_mutex.
 */
void chordis_engine_set_sync_state(bool host_ime_on, bool layer_suppressed);
bool chordis_engine_is_host_ime_on(void);
bool chordis_engine_is_layer_suppressed(void);

/**
 * Optional callbacks invoked (outside ENGINE_LOCK) when local operations change
 * the active logical source ID or layer-suppression mode.
 */
typedef void (*chordis_local_source_change_cb_t)(uint8_t source_id);
typedef void (*chordis_local_src_pressed_cb_t)(uint8_t source_id, int64_t timestamp);
typedef void (*chordis_local_layer_change_cb_t)(bool suppress_layer, int64_t timestamp);
typedef void (*chordis_local_profile_change_cb_t)(uint8_t profile_id, int64_t timestamp);

void chordis_register_local_source_change_cb(chordis_local_source_change_cb_t cb);
void chordis_notify_local_source_change(uint8_t source_id);

void chordis_register_local_src_pressed_cb(chordis_local_src_pressed_cb_t cb);
void chordis_notify_local_src_pressed(uint8_t source_id, int64_t timestamp);

void chordis_register_local_layer_change_cb(chordis_local_layer_change_cb_t cb);
void chordis_notify_local_layer_change(bool suppress_layer, int64_t timestamp);

void chordis_register_local_profile_change_cb(chordis_local_profile_change_cb_t cb);
void chordis_notify_local_profile_change(uint8_t profile_id, int64_t timestamp);

#ifdef CHORDIS_HOST_TEST
/**
 * Arm a deferred AUTO_OFF on the given layer for host unit tests.
 */
void chordis_engine_arm_auto_off_for_test(int layer, int64_t timestamp);

/**
 * Override combo-timeout-ms for host unit tests.
 */
void chordis_engine_set_combo_timeout_for_test(uint32_t combo_timeout_ms);

/**
 * Override char-combo rollover / max-gap parameters for host unit tests.
 */
void chordis_engine_set_combo_rollover_for_test(
    uint32_t combo_max_gap_ms,
    uint32_t combo_sequential_ratio_threshold,
    uint32_t combo_sequential_min_overlap_ms);

/**
 * Override auto-off-ime-keycode for host unit tests.
 */
void chordis_engine_set_auto_off_ime_keycode_for_test(uint32_t keycode);

/**
 * Override default-combo-match-mode for host unit tests.
 */
void chordis_engine_set_default_combo_match_mode_for_test(
    enum chordis_combo_match_mode mode);

/**
 * Override combo-commit-mode for host unit tests.
 */
void chordis_engine_set_combo_commit_mode_for_test(
    enum chordis_combo_commit_mode mode);

/**
 * Override thumb-shift-mode for host unit tests.
 */
void chordis_engine_set_thumb_shift_mode_for_test(
    enum chordis_thumb_shift_mode mode);

/**
 * Configure per-layout configs for host unit tests (NULL/0 clears layouts and
 * restores single-layout global + set 0 mode).
 */
void chordis_engine_set_layouts_for_test(const struct chordis_layout_config *layouts,
                                         size_t layout_count);

/**
 * Return the built-in / current global timing defaults as a starting template
 * for constructing chordis_layout_config in host tests.
 */
struct chordis_timing_config chordis_engine_get_global_timing_for_test(void);

/**
 * Reset per-test release/quick-tap history and timing overrides.
 */
void chordis_engine_reset_test_state(void);

/**
 * Return how many times the active combo index bitmaps have been rebuilt
 * since the last chordis_engine_reset_test_state() call.
 */
uint32_t chordis_engine_get_combo_index_rebuild_count_for_test(void);
#endif

/* ── Character combo support ────────────────────────────────── */

/**
 * Maximum captured position_state_changed events during an undecided hold-tap.
 * Set via Kconfig CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS.
 */
#ifndef CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS
#define CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS 8
#endif

/**
 * Maximum number of character-character combos (e.g. き+や → きゃ).
 * Set via Kconfig CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS.
 */
#ifndef CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS
#define CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS 512
#endif

/**
 * Maximum number of character combos that invoke a ZMK behavior binding.
 * Set via Kconfig CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS.
 */
#ifndef CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS
#define CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS 16
#endif

/**
 * Behavior-binding combo results are encoded in [CHORDIS_COMBO_BINDING_BASE,
 * CDIS_RAW_KEYCODE_THRESHOLD) so they never collide with kana IDs (< KANA_COUNT)
 * or ZMK encoded keycodes (>= CDIS_RAW_KEYCODE_THRESHOLD).
 */
#define CHORDIS_COMBO_BINDING_BASE 0xF000u

struct chordis_char_combo_entry {
    uint32_t kana_a;
    uint32_t kana_b;
    uint32_t kana_c; /* KANA_NONE for 2-key combo; non-zero for direct 3-key combo */
    uint32_t result; /* kana ID, raw keycode, or CHORDIS_COMBO_BINDING_BASE + binding_idx */
    uint8_t  match_mode; /* enum chordis_combo_match_mode */
    uint8_t  set_id;     /* combo set index 0..CHORDIS_MAX_COMBO_SETS-1 */
};

/**
 * Point the engine directly at immutable DT-generated combo and binding tables
 * stored in Flash (RODATA) along with compile-time exact-sized RAM bitmap
 * buffers (`bm_words >= (combo_count + 31) / 32`), avoiding both RODATA
 * duplication and unused-capacity RAM overhead.
 */
void chordis_set_static_char_combos(
    const struct chordis_char_combo_entry *combos, size_t combo_count,
    const struct zmk_behavior_binding *bindings, size_t binding_count,
    uint32_t *effective_bm, uint32_t *chain_stage1_bm,
    uint32_t *direct_triple_bm, size_t bm_words);

/**
 * Point the engine directly at immutable DT-generated per-layout configs
 * stored in Flash (RODATA).
 */
void chordis_set_static_layouts(const struct chordis_layout_config *layouts,
                                size_t layout_count);

#ifdef CHORDIS_HOST_TEST
/**
 * Register a 2-key or direct 3-key character combo into a specific combo set
 * (0..CHORDIS_MAX_COMBO_SETS-1) for host unit tests.
 */
void chordis_register_char_combo3_in_set(uint8_t set_id,
                                         uint32_t kana_a, uint32_t kana_b,
                                         uint32_t kana_c, uint32_t result,
                                         enum chordis_combo_match_mode match_mode);

/**
 * Register a 2-key or direct 3-key binding combo into a specific combo set
 * for host unit tests.
 */
void chordis_register_char_combo3_binding_in_set(
    uint8_t set_id,
    uint32_t kana_a, uint32_t kana_b, uint32_t kana_c,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode);
/**
 * Register a 2-key character combo with explicit match mode (host tests).
 */
void chordis_register_char_combo_with_mode(uint32_t kana_a, uint32_t kana_b,
                                           uint32_t result,
                                           enum chordis_combo_match_mode match_mode);

/**
 * Register a 2-key character combo inheriting default-combo-match-mode.
 */
void chordis_register_char_combo(uint32_t kana_a, uint32_t kana_b, uint32_t result);

/**
 * Register a direct 3-key character combo (or 2-key if kana_c == KANA_NONE)
 * with explicit match mode. A direct 3-key combo never produces output on any
 * 2-key subset; any 2 matching operands hold in combo_pending until the 3rd
 * key arrives or one key releases.
 */
void chordis_register_char_combo3_with_mode(uint32_t kana_a, uint32_t kana_b,
                                            uint32_t kana_c, uint32_t result,
                                            enum chordis_combo_match_mode match_mode);

/**
 * Register a direct 3-key character combo inheriting default-combo-match-mode.
 */
void chordis_register_char_combo3(uint32_t kana_a, uint32_t kana_b,
                                  uint32_t kana_c, uint32_t result);

/**
 * Register a 2-key or direct 3-key character combo that taps a ZMK behavior
 * binding (press then release, outside the engine lock) when matched.
 */
void chordis_register_char_combo3_binding_with_mode(
    uint32_t kana_a, uint32_t kana_b, uint32_t kana_c,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode);

/**
 * Register a 2-key character combo tapping a ZMK behavior binding with
 * explicit match mode.
 */
void chordis_register_char_combo_binding_with_mode(
    uint32_t kana_a, uint32_t kana_b,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode);

/**
 * Register a 2-key character combo tapping a ZMK behavior binding, inheriting
 * default-combo-match-mode.
 */
void chordis_register_char_combo_binding(
    uint32_t kana_a, uint32_t kana_b,
    const struct zmk_behavior_binding *binding);
#endif /* CHORDIS_HOST_TEST */

/**
 * Override hold-tap globals at runtime. Primarily for host tests, which
 * cannot populate timing.* via DT. Production callers should rely on
 * cdis_config; this entry point is safe but rarely needed there.
 *
 * Pass UINT32_MAX for any field to leave the current value unchanged.
 */
#define CHORDIS_KEEP UINT32_MAX
void chordis_engine_set_globals(uint32_t default_tapping_term_ms,
                                uint32_t default_quick_tap_ms,
                                uint32_t hold_after_partner_release_ms);

/**
 * Override require-prior-idle-ms global. Pass CHORDIS_KEEP to leave
 * unchanged. Separate from chordis_engine_set_globals to keep the
 * existing call sites' signatures stable.
 */
void chordis_engine_set_require_prior_idle_global(uint32_t default_require_prior_idle_ms);

/**
 * Override hold-tap flavor and hold-trigger-on-release globals at runtime
 * (primarily for host tests).
 */
void chordis_engine_set_ht_defaults(enum chordis_ht_flavor default_flavor,
                                    bool default_hold_trigger_on_release);
