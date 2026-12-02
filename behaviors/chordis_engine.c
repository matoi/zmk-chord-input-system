/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA shared state machine — implementation.
 *
 * States:
 *   IDLE             — waiting for input
 *   CHAR_WAIT        — char key buffered, waiting for thumb (timeout → unshifted)
 *   CHAR_THUMB_WAIT  — char+thumb buffered, waiting for 2nd char or release
 *                       (spec 5.3 partitioning / 5.4 sequential detection)
 *   THUMB_HELD       — thumb held, shift mode active
 *   THUMB_CHAR_WAIT  — thumb+char buffered (oneshot S5 or combo candidate)
 *
 * Thumb shift modes (cdis_config thumb-shift-mode):
 *   continuous — SandS-style modifier hold; per-thumb tap tracking, last-pressed active.
 *   oneshot    — NICOLA-conformant 1-char consumption, S5 buffering, Process B/D.
 */

#include <errno.h>
#include <limits.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
/* zmk/keymap.h provides:
 *   zmk_keymap_layer_default()
 *   zmk_keymap_get_layer_binding_at_idx()  — used in hold_commit_handler (D-1.5) */
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)
#define CHORDIS_HAS_POSITION_LISTENER 1
#include <zephyr/init.h>
#include <zmk/events/position_state_changed.h>
#else
#define CHORDIS_HAS_POSITION_LISTENER 0
#endif
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/keys.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>
#include <zmk-chordis/timing_trace.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

K_MUTEX_DEFINE(chordis_engine_mutex);

#define ENGINE_LOCK() k_mutex_lock(&chordis_engine_mutex, K_FOREVER)
#define ENGINE_UNLOCK() k_mutex_unlock(&chordis_engine_mutex)

/* ── Timing & per-layout configuration ────────────────────── */

static struct chordis_timing_config global_timing = {
    .timeout_ms = 100,
    .combo_timeout_ms = 300,
    .combo_max_gap_ms = 0,
    .combo_sequential_ratio_threshold = 1,
    .combo_sequential_min_overlap_ms = 20,
    .sequential_ratio_threshold = 2,
    .sequential_min_overlap_ms = 20,
    .thumb_shift_mode = CHORDIS_THUMB_SHIFT_CONTINUOUS,
    .thumb_watchdog_ms = 5000,
    .default_combo_match_mode = CHORDIS_COMBO_MATCH_ANY_FACE,
    .combo_commit_mode = CHORDIS_COMBO_COMMIT_ON_RELEASE,
    .default_ht_flavor = CHORDIS_HT_FLAVOR_BALANCED,
    .default_hold_trigger_on_release = false,
    .default_tapping_term_ms = 200,
    .default_quick_tap_ms    = 0,
    .default_require_prior_idle_ms = 0,
    .hold_after_partner_release_ms = 30,
};

static const struct chordis_layout_config *layout_table;
static size_t layout_count;
#ifdef CHORDIS_HOST_TEST
static const struct chordis_layout_config *static_layout_table;
static size_t static_layout_count;
static struct chordis_layout_config test_layouts[CHORDIS_MAX_LAYOUTS];
static uint8_t test_layout_cset_orders[CHORDIS_MAX_LAYOUTS][CHORDIS_MAX_COMBO_SETS];
static uint32_t combo_index_rebuild_count;
#endif
static int active_layout_idx = -1;
#ifdef CHORDIS_HOST_TEST
static uint32_t active_combo_set_mask = (1u << 0);
#else
static uint32_t active_combo_set_mask = 0u;
#endif
static uint8_t active_combo_set_rank[CHORDIS_MAX_COMBO_SETS];
static bool combo_index_dirty = true;
static int indexed_layout_idx = -2;
static uint32_t indexed_combo_set_mask = 0u;
static enum chordis_combo_match_mode indexed_default_match_mode = CHORDIS_COMBO_MATCH_INHERIT;

static inline void invalidate_combo_index_locked(void) {
    combo_index_dirty = true;
    indexed_layout_idx = -2;
}

static uint32_t layout_combo_set_mask(const struct chordis_layout_config *lay) {
    uint32_t mask = lay->combo_set_mask;
    if (lay->combo_set_order != NULL && lay->combo_set_count > 0u) {
        for (uint8_t i = 0; i < lay->combo_set_count; i++) {
            uint8_t sid = lay->combo_set_order[i];
            if (sid < CHORDIS_MAX_COMBO_SETS) {
                mask |= (1u << sid);
            }
        }
    }
    return mask;
}

static inline const struct chordis_timing_config *active_timing_locked(void) {
    if (active_layout_idx >= 0 && (size_t)active_layout_idx < layout_count &&
        layout_table != NULL) {
        return &layout_table[active_layout_idx].timing;
    }
    return &global_timing;
}

static int find_layout_for_layer_locked(int layer) {
    if (layer <= 0 || layer >= 32 || layout_table == NULL || layout_count == 0) {
        return -1;
    }
    uint32_t bit = 1u << (unsigned)layer;
    for (size_t i = 0; i < layout_count; i++) {
        if ((layout_table[i].layer_mask & bit) != 0u) {
            return (int)i;
        }
    }
    return -1;
}

static inline const struct chordis_timing_config *
timing_for_layer_locked(zmk_keymap_layer_id_t layer) {
    if (layer > 0 && layout_count > 0 && layout_table != NULL) {
        int idx = find_layout_for_layer_locked((int)layer);
        if (idx >= 0) {
            return &layout_table[idx].timing;
        }
        return &global_timing;
    }
    return active_timing_locked();
}

static void apply_layout_for_layer_locked(int layer) {
    int new_idx = find_layout_for_layer_locked(layer);
    uint32_t new_mask;
    if (new_idx >= 0) {
        new_mask = layout_combo_set_mask(&layout_table[new_idx]);
    } else {
#ifdef CHORDIS_HOST_TEST
        new_mask = (layout_count == 0) ? (1u << 0) : 0u;
#else
        new_mask = 0u;
#endif
    }
    /* Keep any previously built combo index cache intact across transitions to
     * inactive/default layers (new_mask == 0); ensure_combo_index_locked()
     * checks indexed_layout_idx / indexed_combo_set_mask and only rebuilds
     * when switching to a genuinely different active layout. */
    active_layout_idx = new_idx;
    active_combo_set_mask = new_mask;
}

/* ── ZMK-compatible last_tapped (press-timestamp based) ──── */

struct chordis_last_tapped {
    int32_t position;   /* INT32_MIN for non-position / raw keycode */
    int64_t timestamp;  /* press timestamp */
    bool    valid;
};

static struct chordis_last_tapped last_tapped = {
    .position = INT32_MIN,
    .timestamp = 0,
    .valid = false,
};

static void record_last_tapped_pos_locked(uint32_t position, int64_t press_ts) {
    if (!last_tapped.valid || press_ts >= last_tapped.timestamp) {
        last_tapped.position = (int32_t)position;
        last_tapped.timestamp = press_ts;
        last_tapped.valid = true;
    }
}

#if CHORDIS_HAS_POSITION_LISTENER
static void record_last_tapped_keycode_locked(int64_t press_ts) {
    /* Strict '>' matches ZMK behavior_hold_tap.c: romaji keycodes emitted at
     * t->pressed_ts do not clobber last_tapped.position for quick-tap checks. */
    if (!last_tapped.valid || press_ts > last_tapped.timestamp) {
        last_tapped.position = INT32_MIN;
        last_tapped.timestamp = press_ts;
        last_tapped.valid = true;
    }
}
#endif

/* ── Registered Chordis behavior API table ───────────────── */

#define CHORDIS_MAX_BEHAVIOR_APIS 12

struct chordis_behavior_api_entry {
    const void *api;
    enum chordis_binding_kind kind;
    chordis_behavior_kana_fn_t get_kana_fn;
};

static struct chordis_behavior_api_entry behavior_api_table[CHORDIS_MAX_BEHAVIOR_APIS];
static size_t behavior_api_count = 0;

void chordis_register_behavior_api(const void *api,
                                   enum chordis_binding_kind kind,
                                   chordis_behavior_kana_fn_t get_kana_fn) {
    if (api == NULL) {
        return;
    }
    ENGINE_LOCK();
    for (size_t i = 0; i < behavior_api_count; i++) {
        if (behavior_api_table[i].api == api) {
            behavior_api_table[i].kind = kind;
            behavior_api_table[i].get_kana_fn = get_kana_fn;
            ENGINE_UNLOCK();
            return;
        }
    }
    if (behavior_api_count < CHORDIS_MAX_BEHAVIOR_APIS) {
        behavior_api_table[behavior_api_count++] = (struct chordis_behavior_api_entry){
            .api = api,
            .kind = kind,
            .get_kana_fn = get_kana_fn,
        };
    }
    ENGINE_UNLOCK();
}

#if CHORDIS_HAS_POSITION_LISTENER
static bool is_transparent_behavior(const char *behavior_dev) {
    if (behavior_dev == NULL) {
        return false;
    }
#if defined(CHORDIS_ADAPTER_HOST_TEST)
    return strcmp(behavior_dev, "trans") == 0;
#elif DT_HAS_COMPAT_STATUS_OKAY(zmk_behavior_transparent)
    return strcmp(behavior_dev,
                  DEVICE_DT_NAME(DT_INST(0, zmk_behavior_transparent))) == 0;
#else
    return false;
#endif
}

static enum chordis_binding_kind
resolve_effective_binding_kind_locked(uint32_t position,
                                      const uint32_t **kana_out,
                                      bool *has_binding_out,
                                      zmk_keymap_layer_id_t *layer_out) {
    if (kana_out != NULL) {
        *kana_out = NULL;
    }
    if (has_binding_out != NULL) {
        *has_binding_out = false;
    }
    if (layer_out != NULL) {
        *layer_out = 0;
    }

    zmk_keymap_layer_id_t default_layer = zmk_keymap_layer_default();
    int highest_idx = (int)zmk_keymap_highest_layer_active();
    const struct zmk_behavior_binding *effective = NULL;
    zmk_keymap_layer_id_t effective_layer = 0;

    for (int idx = highest_idx; idx >= 0; idx--) {
        zmk_keymap_layer_id_t layer_id =
            zmk_keymap_layer_index_to_id((zmk_keymap_layer_index_t)idx);
        if (layer_id == ZMK_KEYMAP_LAYER_ID_INVAL ||
            !zmk_keymap_layer_active(layer_id)) {
            continue;
        }
        const struct zmk_behavior_binding *b =
            zmk_keymap_get_layer_binding_at_idx(layer_id, (uint8_t)position);
        if (b != NULL && b->behavior_dev != NULL &&
            !is_transparent_behavior(b->behavior_dev)) {
            effective = b;
            effective_layer = layer_id;
            break;
        }
        if (layer_id == default_layer) {
            break;
        }
    }

    if (effective == NULL || effective->behavior_dev == NULL) {
        return CHORDIS_BINDING_EXTERNAL;
    }
    if (has_binding_out != NULL) {
        *has_binding_out = true;
    }
    if (layer_out != NULL) {
        *layer_out = effective_layer;
    }

    const struct device *dev = zmk_behavior_get_binding(effective->behavior_dev);
    if (dev == NULL || dev->api == NULL) {
        return CHORDIS_BINDING_EXTERNAL;
    }
    for (size_t i = 0; i < behavior_api_count; i++) {
        if (behavior_api_table[i].api == dev->api) {
            if (kana_out != NULL && behavior_api_table[i].get_kana_fn != NULL) {
                *kana_out = behavior_api_table[i].get_kana_fn(dev);
            }
            return behavior_api_table[i].kind;
        }
    }
    return CHORDIS_BINDING_EXTERNAL;
}
#endif /* CHORDIS_HAS_POSITION_LISTENER */

/* ── Active layer & deferred mode-off state ──────────────── */

enum chordis_pending_off_cause {
    CHORDIS_PENDING_OFF_NONE = 0,
    CHORDIS_PENDING_OFF_HOST_SYNC,
    CHORDIS_PENDING_OFF_AUTO_OFF,
};

static int chordis_active_layer = -1;
static bool chordis_host_ime_on;
static bool chordis_layer_suppressed;
static uint32_t auto_off_ime_keycode = LANG2;
static bool auto_off_ime_keycode_explicit;

/* Deferred mode-off / layer-transition dismissal:
 * Shared between auto-off-keys (flush + deactivate + auto-off keycode) and
 * external host-sync layer transitions (cancel + deactivate [+ activate next],
 * no keycode). When modifiers, a confirmed hold-tap, or a binding release retry
 * are active, transition is deferred until they clear naturally. */
static int chordis_pending_off_layer = -1;
static int chordis_pending_next_layer;
static enum chordis_pending_off_cause chordis_pending_off_cause =
    CHORDIS_PENDING_OFF_NONE;
static struct k_work_delayable chordis_pending_off_work;
static bool chordis_pending_off_work_initialized;
static int64_t chordis_pending_off_timestamp;
static chordis_local_source_change_cb_t chordis_local_source_change_cb;
static chordis_local_src_pressed_cb_t chordis_local_src_pressed_cb;
static chordis_local_layer_change_cb_t chordis_local_layer_change_cb;
static chordis_local_profile_change_cb_t chordis_local_profile_change_cb;

static void chordis_pending_off_work_handler(struct k_work *work);

static void clear_pending_off_locked(void) {
    chordis_pending_off_layer = -1;
    chordis_pending_next_layer = 0;
    chordis_pending_off_cause = CHORDIS_PENDING_OFF_NONE;
    if (chordis_pending_off_work_initialized) {
        k_work_cancel_delayable(&chordis_pending_off_work);
    }
}

static void schedule_pending_off_locked(int64_t timestamp) {
    if (!chordis_pending_off_work_initialized) {
        k_work_init_delayable(&chordis_pending_off_work,
                              chordis_pending_off_work_handler);
        chordis_pending_off_work_initialized = true;
    }
    chordis_pending_off_timestamp = timestamp;
    k_work_reschedule(&chordis_pending_off_work, K_MSEC(0));
}

void chordis_set_active_layer(int layer) {
    ENGINE_LOCK();
    chordis_active_layer = layer;
    apply_layout_for_layer_locked(layer);
    clear_pending_off_locked();
    LOG_DBG("chordis active layer set to %d (layout=%d mask=0x%08x)",
            layer, active_layout_idx, active_combo_set_mask);
    ENGINE_UNLOCK();
}

void chordis_clear_active_layer(void) {
    ENGINE_LOCK();
    chordis_active_layer = -1;
    apply_layout_for_layer_locked(-1);
    clear_pending_off_locked();
    LOG_DBG("chordis active layer cleared");
    ENGINE_UNLOCK();
}

int chordis_engine_get_active_layer(void) {
    ENGINE_LOCK();
    int layer = chordis_active_layer;
    ENGINE_UNLOCK();
    return layer;
}

bool chordis_engine_is_pending_off(void) {
    ENGINE_LOCK();
    bool pending = chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE;
    ENGINE_UNLOCK();
    return pending;
}

void chordis_engine_set_sync_state(bool host_ime_on, bool layer_suppressed) {
    ENGINE_LOCK();
    chordis_host_ime_on = host_ime_on;
    chordis_layer_suppressed = layer_suppressed;
    ENGINE_UNLOCK();
}

bool chordis_engine_is_host_ime_on(void) {
    ENGINE_LOCK();
    bool on = chordis_host_ime_on;
    ENGINE_UNLOCK();
    return on;
}

bool chordis_engine_is_layer_suppressed(void) {
    ENGINE_LOCK();
    bool suppressed = chordis_layer_suppressed;
    ENGINE_UNLOCK();
    return suppressed;
}

void chordis_clear_pending_off(void) {
    ENGINE_LOCK();
    clear_pending_off_locked();
    ENGINE_UNLOCK();
}

void chordis_register_local_source_change_cb(chordis_local_source_change_cb_t cb) {
    chordis_local_source_change_cb = cb;
}

void chordis_notify_local_source_change(uint8_t source_id) {
    chordis_local_source_change_cb_t cb = chordis_local_source_change_cb;
    if (cb != NULL) {
        cb(source_id);
    }
    chordis_state_publish();
}

void chordis_register_local_src_pressed_cb(chordis_local_src_pressed_cb_t cb) {
    chordis_local_src_pressed_cb = cb;
}

void chordis_notify_local_src_pressed(uint8_t source_id, int64_t timestamp) {
    chordis_local_source_change_cb_t src_cb = chordis_local_source_change_cb;
    if (src_cb != NULL) {
        src_cb(source_id);
    }
    chordis_local_src_pressed_cb_t cb = chordis_local_src_pressed_cb;
    if (cb != NULL) {
        cb(source_id, timestamp);
    }
    chordis_state_publish();
}

void chordis_register_local_layer_change_cb(chordis_local_layer_change_cb_t cb) {
    chordis_local_layer_change_cb = cb;
}

void chordis_notify_local_layer_change(bool suppress_layer, int64_t timestamp) {
    chordis_local_layer_change_cb_t cb = chordis_local_layer_change_cb;
    if (cb != NULL) {
        cb(suppress_layer, timestamp);
    }
    chordis_state_publish();
}

void chordis_register_local_profile_change_cb(chordis_local_profile_change_cb_t cb) {
    chordis_local_profile_change_cb = cb;
}

void chordis_notify_local_profile_change(uint8_t profile_id, int64_t timestamp) {
    chordis_local_profile_change_cb_t cb = chordis_local_profile_change_cb;
    if (cb != NULL) {
        cb(profile_id, timestamp);
    }
    chordis_state_publish();
}

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_config)
BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zmk_chord_input_config) <= 1,
             "at most one okay zmk,chord-input-config node is supported");
#define NC_CFG_NODE DT_INST(0, zmk_chord_input_config)

#define CHORDIS_ASSERT_CFG_RANGE(prop, min_value, max_value)                                      \
    BUILD_ASSERT(DT_PROP(NC_CFG_NODE, prop) >= (min_value) &&                                    \
                     DT_PROP(NC_CFG_NODE, prop) <= (max_value),                                  \
                 #prop " is outside its supported range")

#define CHORDIS_ASSERT_CFG_RANGE_OR(prop, def, min_value, max_value)                              \
    BUILD_ASSERT(DT_PROP_OR(NC_CFG_NODE, prop, def) >= (min_value) &&                             \
                     DT_PROP_OR(NC_CFG_NODE, prop, def) <= (max_value),                           \
                 #prop " is outside its supported range")

CHORDIS_ASSERT_CFG_RANGE(timeout_ms, 1, 300);
CHORDIS_ASSERT_CFG_RANGE(combo_timeout_ms, 1, 1000);
CHORDIS_ASSERT_CFG_RANGE_OR(combo_max_gap_ms, 0, 0, 1000);
CHORDIS_ASSERT_CFG_RANGE_OR(combo_sequential_ratio_threshold, 1, 0, 5);
CHORDIS_ASSERT_CFG_RANGE_OR(combo_sequential_min_overlap_ms, 20, 0, 500);
CHORDIS_ASSERT_CFG_RANGE(sequential_ratio_threshold, 1, 5);
CHORDIS_ASSERT_CFG_RANGE(sequential_min_overlap_ms, 0, 500);
CHORDIS_ASSERT_CFG_RANGE(thumb_watchdog_ms, 1000, 60000);
CHORDIS_ASSERT_CFG_RANGE(default_tapping_term_ms, 1, 60000);
CHORDIS_ASSERT_CFG_RANGE(default_quick_tap_ms, 0, 60000);
CHORDIS_ASSERT_CFG_RANGE(default_require_prior_idle_ms, 0, 60000);
CHORDIS_ASSERT_CFG_RANGE(hold_after_partner_release_ms, 0, 60000);

#if DT_NODE_HAS_PROP(NC_CFG_NODE, auto_off_keys)
#define CHORDIS_AUTO_OFF_ENABLED 1

#define AUTO_OFF_ENTRY(node, prop, idx) DT_PROP_BY_IDX(node, prop, idx),
static const uint32_t auto_off_keys[] = {
    DT_FOREACH_PROP_ELEM(NC_CFG_NODE, auto_off_keys, AUTO_OFF_ENTRY)
};
BUILD_ASSERT((ARRAY_SIZE(auto_off_keys) % 2) == 0,
             "auto-off-keys must contain (modifier mask, keycode) pairs");
#define AUTO_OFF_PAIR_COUNT (ARRAY_SIZE(auto_off_keys) / 2)

#endif /* DT_NODE_HAS_PROP auto_off_keys */
#endif /* DT_HAS_COMPAT_STATUS_OKAY */

/* ── Per-position char key tracker ─────────────────────────
 * Replaces the fixed buffered_kana/buffered_kana_2 pair from the old
 * singleton state. Each active character key (in CHAR_WAIT etc.) occupies
 * one slot. Ordering is by pressed_ts, not slot index.
 *
 * Phase 2 will extend this struct with per-key hold-tap fields
 * (tapping_term_ms, hold_binding, resolution state, own timer).
 */

#ifndef CONFIG_ZMK_CHORDIS_MAX_TRACKERS
#define CONFIG_ZMK_CHORDIS_MAX_TRACKERS 10
#endif
#define CHORDIS_MAX_TRACKERS CONFIG_ZMK_CHORDIS_MAX_TRACKERS

enum tracker_resolution {
    TRK_UNDECIDED,    /* pressed, tap/hold not yet decided */
    TRK_TAP_PENDING,  /* tap confirmed, output may still be pending */
    TRK_HOLD,         /* hold confirmed, hold_binding active */
};

enum ht_hold_source {
    HT_HOLD_NONE = 0,
    HT_HOLD_TIMER,
    HT_HOLD_INTERRUPT,
};

enum ht_decision_moment {
    HT_OTHER_KEY_DOWN,
    HT_OTHER_KEY_UP,
    HT_TIMER_EVENT,
    HT_COMBO_GRACE_TIMER_EVENT,
};

enum ht_decision_status {
    HT_STATUS_UNDECIDED = 0,
    HT_STATUS_TAP,
    HT_STATUS_HOLD_TIMER,
    HT_STATUS_HOLD_INTERRUPT,
};

#define CHORDIS_HOLD_RELEASE_RETRY_MAX_ATTEMPTS 100

struct key_tracker {
    /* 8-byte aligned fields first to minimize struct padding. */
    int64_t                       pressed_ts;
    int64_t                       combo_deadline;
    int64_t                       tapping_term_deadline;
    int64_t                       released_ts;
    int64_t                       hold_commit_deadline;
    int64_t                       combo_grace_deadline;
    struct zmk_behavior_binding_event press_event;

    /* 4-byte aligned structs, pointers, and 32-bit fields. */
    struct k_work_delayable       tapping_term_timer;
    struct k_work_delayable       hold_commit_timer;
    struct zmk_behavior_binding   hold_binding;
    struct zmk_behavior_binding   pt_tap_binding;
    uint32_t                      kana[CHORDIS_KANA_SLOTS];
    const int32_t                *hold_trigger_positions;
    uint32_t                      position;
    uint32_t                      tapping_term_ms;
    uint32_t                      quick_tap_ms;
    uint32_t                      hold_after_partner_release_ms;
    uint32_t                      hold_commit_delay_ms;
    uint32_t                      hold_commit_ht_mask;
    uint32_t                      hold_trigger_positions_count;
    int32_t                       first_other_pressed_pos;
    int32_t                       first_other_released_pos;
    enum tracker_resolution       resolution;
    enum chordis_ht_flavor        ht_flavor;
    enum ht_hold_source           hold_source;

    /* 1-byte fields grouped at tail. */
    uint8_t                       hold_release_attempts;
    uint8_t                       pt_tap_layer;
    bool                          in_use;
    bool                          combo_eligible;
    bool                          char_timeout_expired;
    bool                          has_hold;
    bool                          ht_configured;
    bool                          hold_release_pending;
    bool                          tapping_term_timer_inited;
    bool                          awaiting_hold_commit;
    bool                          hold_commit_timer_inited;
    bool                          blocked_by_prior_plain;
    bool                          hold_trigger_on_release;
    bool                          partner_is_combo_ambiguous;
    bool                          waiting_combo_grace;
    bool                          passthrough_tap;
    bool                          pt_tap_active;
};

enum deferred_release_type {
    DEFERRED_CHAR_RELEASE,
    DEFERRED_THUMB_RELEASE,
};

struct deferred_release_event {
    struct zmk_behavior_binding_event event;
    enum deferred_release_type type;
    enum chordis_thumb_side thumb_side;
    bool in_use;
};

/* Release-gap window for HT vs combo partner balancing (Slice D-1).
 * When the plain combo partner B is released while HT-UNDECIDED A is held,
 * we wait this many ms for A's release before deciding combo vs hold. */
/* Wait window after a plain combo partner is released before the engine
 * commits an HT-undecided peer to HOLD. Each HT may tune the grace period;
 * when multiple HTs share a plain release, the engine uses the maximum
 * resolved value so a short-window peer cannot truncate a longer one. */

#define CHORDIS_NO_POSITION UINT32_MAX

enum chordis_action_kind {
    CHORDIS_ACT_KANA,
    CHORDIS_ACT_RAW_KEYCODE_TAP,
    CHORDIS_ACT_BINDING_TAP,
};

struct chordis_action {
    union {
        struct {
            int64_t timestamp;
            uint32_t code;
        } key;
        struct {
            struct zmk_behavior_binding_event event;
            struct zmk_behavior_binding binding;
        } tap;
    } u;
    uint8_t kind; /* enum chordis_action_kind */
};

#define CHORDIS_ACTION_QUEUE_CAP (CHORDIS_MAX_TRACKERS * 2 + 8)

static struct {
    struct chordis_action items[CHORDIS_ACTION_QUEUE_CAP];
    size_t head;
    size_t count;
} action_q;

static void output_kana_unlocked(uint32_t kana_id, int64_t timestamp);

static void execute_one_action_unlocked(const struct chordis_action *act) {
    switch (act->kind) {
    case CHORDIS_ACT_KANA:
        output_kana_unlocked(act->u.key.code, act->u.key.timestamp);
        break;
    case CHORDIS_ACT_RAW_KEYCODE_TAP:
        raise_zmk_keycode_state_changed_from_encoded(act->u.key.code, true,
                                                     act->u.key.timestamp);
        raise_zmk_keycode_state_changed_from_encoded(act->u.key.code, false,
                                                     act->u.key.timestamp);
        break;
    case CHORDIS_ACT_BINDING_TAP: {
        int ret = zmk_behavior_invoke_binding(&act->u.tap.binding, act->u.tap.event, true);
        if (ret < 0) {
            LOG_ERR("binding tap press failed: pos=%d err=%d; suppressing release",
                    act->u.tap.event.position, ret);
            return;
        }
        ret = chordis_binding_release_or_defer(&act->u.tap.binding, act->u.tap.event);
        if (ret < 0) {
            LOG_ERR("binding tap release failed: pos=%d err=%d; deferred",
                    act->u.tap.event.position, ret);
        }
        break;
    }
    }
}

static bool pop_action_locked(struct chordis_action *out) {
    if (action_q.count == 0) {
        return false;
    }
    *out = action_q.items[action_q.head];
    action_q.head = (action_q.head + 1) % CHORDIS_ACTION_QUEUE_CAP;
    action_q.count--;
    return true;
}

static void push_action_locked(const struct chordis_action *act) {
    if (action_q.count >= CHORDIS_ACTION_QUEUE_CAP) {
        /* Drain the oldest entry outside the lock before pushing so output is
         * never dropped even under extreme bursts. */
        struct chordis_action oldest;
        if (pop_action_locked(&oldest)) {
            ENGINE_UNLOCK();
            execute_one_action_unlocked(&oldest);
            ENGINE_LOCK();
        }
    }
    size_t tail = (action_q.head + action_q.count) % CHORDIS_ACTION_QUEUE_CAP;
    action_q.items[tail] = *act;
    action_q.count++;
}

static void drain_actions_while_locked(void) {
    struct chordis_action act;
    while (pop_action_locked(&act)) {
        ENGINE_UNLOCK();
        execute_one_action_unlocked(&act);
        ENGINE_LOCK();
    }
}

static void engine_unlock_and_dispatch(void) {
    struct chordis_action act;
    while (pop_action_locked(&act)) {
        ENGINE_UNLOCK();
        execute_one_action_unlocked(&act);
        ENGINE_LOCK();
    }
    ENGINE_UNLOCK();
}

static void enqueue_raw_keycode_tap_locked(uint32_t encoded, int64_t timestamp) {
    if (encoded == 0) {
        return;
    }
    struct chordis_action act = {
        .u.key = { .timestamp = timestamp, .code = encoded },
        .kind = CHORDIS_ACT_RAW_KEYCODE_TAP,
    };
    push_action_locked(&act);
}

static void enqueue_binding_tap_locked(const struct zmk_behavior_binding *binding,
                                       struct zmk_behavior_binding_event event) {
    struct chordis_action act = {
        .u.tap = { .event = event, .binding = *binding },
        .kind = CHORDIS_ACT_BINDING_TAP,
    };
    push_action_locked(&act);
}

/* ── Singleton state machine ──────────────────────────────── */

static struct {
    /* 8-byte aligned fields first. */
    struct key_tracker chars[CHORDIS_MAX_TRACKERS];
    struct {
        int64_t  pressed_ts;
        struct zmk_behavior_binding_event press_event;
        struct zmk_behavior_binding tap_binding;
        uint32_t position;
        enum chordis_thumb_side side;
        bool     held;
        bool     used;
        bool     consumed;
    } thumb_slots[CHORDIS_MAX_TRACKERS];
    struct {
        int64_t  pressed_ts;
        uint32_t position;
        bool     held;
        bool     ht_configured;
    } char_slots[CHORDIS_MAX_TRACKERS];
    struct deferred_release_event deferred_releases[CHORDIS_MAX_TRACKERS * 2];

    int64_t  thumb_timestamp;
    int64_t  buffered_thumb_ts;
    int64_t  timeout_deadline;
    int64_t  watchdog_deadline;
    int64_t  combo_deadline;
    struct zmk_behavior_binding_event thumb_press_event;
    struct zmk_behavior_binding_event buffered_thumb_press_event;

    /* 4-byte aligned fields. */
    struct k_work_delayable timeout_work;
    struct k_work_delayable watchdog_work;
    struct zmk_behavior_binding thumb_tap_binding;
    struct zmk_behavior_binding buffered_thumb_tap_binding;
    enum chordis_state_id state;
    enum chordis_thumb_side active_thumb;
    enum chordis_thumb_side buffered_thumb_side;
    uint32_t thumb_position;
    uint32_t buffered_thumb_position;
    uint32_t combo_pending_mask;
    uint32_t buffered_char_position;

    /* 1-byte fields grouped at tail. */
    bool     thumb_used;          /* mirrors active thumb slot's used state */
    bool     combo_pending;
    bool     has_buffered_char;
    bool     timer_initialized;
    bool     deferred_release_recovery_needed;
} sm;

/* ── Physical thumb-slot helpers ──────────────────────────────
 * Aggregate tracking for overlapping thumb/shift keys. active_thumb is the
 * logical shift source for NEW input; each slot tracks its own used/consumed
 * lifecycle so overlapping thumbs keep independent shift and tap state.
 */

static bool is_oneshot_thumb_mode(void) {
    return active_timing_locked()->thumb_shift_mode == CHORDIS_THUMB_SHIFT_ONESHOT;
}

static bool thumb_mark_pressed(enum chordis_thumb_side side,
                               const struct zmk_behavior_binding *tap,
                               struct zmk_behavior_binding_event event) {
    int free_slot = -1;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.thumb_slots[i].held && sm.thumb_slots[i].position == event.position) {
            free_slot = i;
            break;
        }
        if (!sm.thumb_slots[i].held && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) {
        LOG_ERR("thumb tracker table full; position=%u", event.position);
        return false;
    }
    sm.thumb_slots[free_slot].held        = true;
    sm.thumb_slots[free_slot].used        = false;
    sm.thumb_slots[free_slot].consumed    = false;
    sm.thumb_slots[free_slot].side        = side;
    sm.thumb_slots[free_slot].pressed_ts  = event.timestamp;
    sm.thumb_slots[free_slot].tap_binding = *tap;
    sm.thumb_slots[free_slot].press_event = event;
    sm.thumb_slots[free_slot].position    = event.position;
    return true;
}

static int thumb_find_slot_by_position(uint32_t position) {
    if (position == CHORDIS_NO_POSITION) {
        return -1;
    }
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.thumb_slots[i].held && sm.thumb_slots[i].position == position) {
            return i;
        }
    }
    return -1;
}

static void thumb_mark_slot_used(uint32_t position, bool consume) {
    int slot = thumb_find_slot_by_position(position);
    if (slot >= 0) {
        sm.thumb_slots[slot].used = true;
        if (consume || is_oneshot_thumb_mode()) {
            sm.thumb_slots[slot].consumed = true;
        }
    }
    if (sm.thumb_position == position && position != CHORDIS_NO_POSITION) {
        sm.thumb_used = true;
    }
}

static void thumb_mark_released(uint32_t position) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.thumb_slots[i].held && sm.thumb_slots[i].position == position) {
            sm.thumb_slots[i].held = false;
            sm.thumb_slots[i].used = false;
            sm.thumb_slots[i].consumed = false;
            return;
        }
    }
}

static bool thumb_position_held(uint32_t position) {
    return thumb_find_slot_by_position(position) >= 0;
}

static bool char_mark_pressed(uint32_t position, int64_t ts, bool ht_configured) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.char_slots[i].held && sm.char_slots[i].position == position) {
            sm.char_slots[i].pressed_ts = ts;
            sm.char_slots[i].ht_configured = ht_configured;
            return true;
        }
    }
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!sm.char_slots[i].held) {
            sm.char_slots[i].held      = true;
            sm.char_slots[i].ht_configured = ht_configured;
            sm.char_slots[i].position  = position;
            sm.char_slots[i].pressed_ts = ts;
            return true;
        }
    }
    LOG_ERR("physical char tracker table full; position=%u", position);
    return false;
}

static bool char_mark_released(uint32_t position) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.char_slots[i].held && sm.char_slots[i].position == position) {
            bool ht_configured = sm.char_slots[i].ht_configured;
            sm.char_slots[i].held = false;
            sm.char_slots[i].ht_configured = false;
            return ht_configured;
        }
    }
    return false;
}

static bool char_position_held(uint32_t position) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.char_slots[i].held && sm.char_slots[i].position == position) {
            return true;
        }
    }
    return false;
}

static void char_clear_all_physical(void) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        sm.char_slots[i].held = false;
        sm.char_slots[i].ht_configured = false;
    }
}

static void thumb_clear_all_physical(void) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        sm.thumb_slots[i].held = false;
        sm.thumb_slots[i].used = false;
        sm.thumb_slots[i].consumed = false;
    }
}

/* Returns the slot index of the newest eligible held thumb, or -1.
 * In oneshot mode, consumed thumbs are ignored logically even while
 * physically held. */
static int thumb_newest_eligible(void) {
    bool found = false;
    int64_t newest_ts = 0;
    int newest = -1;
    bool oneshot = is_oneshot_thumb_mode();
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!sm.thumb_slots[i].held) continue;
        if (oneshot && sm.thumb_slots[i].consumed) continue;
        if (!found || sm.thumb_slots[i].pressed_ts > newest_ts ||
            (sm.thumb_slots[i].pressed_ts == newest_ts &&
             sm.thumb_slots[i].position > sm.thumb_slots[newest].position)) {
            newest    = i;
            newest_ts = sm.thumb_slots[i].pressed_ts;
            found     = true;
        }
    }
    return newest;
}

static bool thumb_any_eligible(void) {
    return thumb_newest_eligible() >= 0;
}

/* Copy physical slot state into the logical sm.active_thumb / tap_binding /
 * position / used fields so active state mirrors the driving thumb slot. */
static void thumb_promote_active(int slot) {
    if (slot < 0 || slot >= CHORDIS_MAX_TRACKERS || !sm.thumb_slots[slot].held) return;
    sm.active_thumb       = sm.thumb_slots[slot].side;
    sm.thumb_timestamp    = sm.thumb_slots[slot].pressed_ts;
    sm.thumb_tap_binding  = sm.thumb_slots[slot].tap_binding;
    sm.thumb_press_event  = sm.thumb_slots[slot].press_event;
    sm.thumb_position     = sm.thumb_slots[slot].position;
    sm.thumb_used         = sm.thumb_slots[slot].used;
}

/* ── Hold-tap event capture queue (ZMK separator-array pattern) ─ */

static struct key_tracker *undecided_ht = NULL;

#if CHORDIS_HAS_POSITION_LISTENER
struct chordis_captured_event {
    bool active;
    struct zmk_position_state_changed_event ev;
};

static struct chordis_captured_event
    ht_captured_events[CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS];
static const uint32_t *ht_captured_char_kana[2];
static int64_t         ht_captured_char_ts[2];
static size_t          ht_captured_char_count = 0;

static int chordis_position_listener(const zmk_event_t *eh);
ZMK_LISTENER(chordis_ht_listener, chordis_position_listener);
ZMK_SUBSCRIPTION(chordis_ht_listener, zmk_position_state_changed);

static int ht_capture_event_locked(const struct zmk_position_state_changed_event *ev) {
    for (size_t i = 0; i < CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS; i++) {
        if (!ht_captured_events[i].active) {
            ht_captured_events[i].active = true;
            ht_captured_events[i].ev = *ev;
            return 0;
        }
    }
    return -ENOMEM;
}

static bool ht_have_captured_keydown_locked(uint32_t position) {
    for (size_t i = 0; i < CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS; i++) {
        if (!ht_captured_events[i].active) {
            return false;
        }
        if (ht_captured_events[i].ev.data.position == position &&
            ht_captured_events[i].ev.data.state) {
            return true;
        }
    }
    return false;
}

static void ht_clear_captured_locked(void) {
    for (size_t i = 0; i < CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS; i++) {
        ht_captured_events[i].active = false;
    }
    ht_captured_char_count = 0;
}

/* Replay all events captured for the just-resolved undecided_ht.
 * Uses ZMK's separator-gap technique: popping index i clears slot i before
 * raising the event so any nested undecided_ht created during replay captures
 * subsequent events starting at slot 0 without colliding with un-replayed
 * events at index > i. MUST be called with chordis_engine_mutex unlocked. */
static void ht_replay_captured_unlocked(void) {
    for (size_t i = 0; i < CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS; i++) {
        ENGINE_LOCK();
        if (!ht_captured_events[i].active) {
            ENGINE_UNLOCK();
            return;
        }
        struct zmk_position_state_changed_event ev = ht_captured_events[i].ev;
        ht_captured_events[i].active = false;
        ENGINE_UNLOCK();

        LOG_DBG("chordis_ht: replay pos=%u state=%d ts=%lld",
                ev.data.position, ev.data.state, (long long)ev.data.timestamp);
        ZMK_EVENT_RAISE_AT(ev, chordis_ht_listener);
    }
}
#else
static void ht_clear_captured_locked(void) {}
#endif /* CHORDIS_HAS_POSITION_LISTENER */

/* ── Tracker helpers ──────────────────────────────────────── */

static void tapping_term_handler_locked(struct k_work *work);
static void hold_commit_handler_locked(struct k_work *work);
static int chordis_engine_flush_locked(int64_t timestamp);
static void tapping_term_handler(struct k_work *work) {
    ENGINE_LOCK();
    tapping_term_handler_locked(work);
    engine_unlock_and_dispatch();
}
static void hold_commit_handler(struct k_work *work) {
    ENGINE_LOCK();
    hold_commit_handler_locked(work);
    engine_unlock_and_dispatch();
}
static struct key_tracker *tracker_find_by_position(uint32_t position);

static inline bool tracker_is_kana_active(const struct key_tracker *t) {
    return t != NULL && t->in_use && t->resolution != TRK_HOLD &&
           !t->passthrough_tap;
}

/** Allocate a free tracker slot. Returns NULL if all slots are in use. */
static struct key_tracker *tracker_alloc(void) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!sm.chars[i].in_use) {
            struct key_tracker *t = &sm.chars[i];
            t->in_use          = true;
            memset(&t->press_event, 0, sizeof(t->press_event));
            t->resolution      = TRK_UNDECIDED;
            t->combo_eligible  = false;
            t->combo_deadline  = 0;
            t->char_timeout_expired = false;
            t->has_hold        = false;
            t->ht_configured   = false;
            t->ht_flavor       = CHORDIS_HT_FLAVOR_BALANCED;
            t->hold_release_pending = false;
            t->hold_release_attempts = 0;
            t->awaiting_hold_commit = false;
            t->hold_commit_delay_ms = 0;
            t->hold_commit_deadline = 0;
            t->hold_commit_ht_mask = 0;
            t->tapping_term_deadline = 0;
            t->blocked_by_prior_plain = false;
            t->hold_trigger_positions       = NULL;
            t->hold_trigger_positions_count = 0;
            t->hold_trigger_on_release      = false;
            t->hold_source                  = HT_HOLD_NONE;
            t->first_other_pressed_pos      = -1;
            t->first_other_released_pos     = -1;
            t->partner_is_combo_ambiguous   = false;
            t->waiting_combo_grace          = false;
            t->combo_grace_deadline         = 0;
            t->passthrough_tap              = false;
            t->pt_tap_active                = false;
            t->pt_tap_layer                 = 0;
            memset(&t->pt_tap_binding, 0, sizeof(t->pt_tap_binding));
            if (!t->tapping_term_timer_inited) {
                k_work_init_delayable(&t->tapping_term_timer, tapping_term_handler);
                t->tapping_term_timer_inited = true;
            }
            if (!t->hold_commit_timer_inited) {
                k_work_init_delayable(&t->hold_commit_timer, hold_commit_handler);
                t->hold_commit_timer_inited = true;
            }
            return t;
        }
    }
    LOG_WRN("tracker table full");
    return NULL;
}

/** Free a tracker slot. */
static void tracker_free(struct key_tracker *t) {
    if (!t) return;
    if (t->tapping_term_timer_inited) {
        k_work_cancel_delayable(&t->tapping_term_timer);
    }
    if (t->hold_commit_timer_inited) {
        k_work_cancel_delayable(&t->hold_commit_timer);
    }
    if (undecided_ht == t) {
        undecided_ht = NULL;
    }
    int freed_index = (int)(t - sm.chars);
    if (freed_index >= 0 && freed_index < CHORDIS_MAX_TRACKERS) {
        uint32_t bit = 1u << freed_index;
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            sm.chars[i].hold_commit_ht_mask &= ~bit;
        }
        if (sm.combo_pending_mask & bit) {
            sm.combo_pending = false;
            sm.combo_pending_mask = 0;
            sm.combo_deadline = 0;
        }
    }
    if (sm.has_buffered_char &&
        sm.buffered_char_position == t->position) {
        sm.has_buffered_char = false;
    }
    t->in_use          = false;
    t->has_hold        = false;
    t->hold_release_pending = false;
    t->hold_release_attempts = 0;
    t->awaiting_hold_commit = false;
    t->hold_commit_delay_ms = 0;
    t->hold_commit_deadline = 0;
    t->hold_commit_ht_mask = 0;
    t->blocked_by_prior_plain = false;
    t->hold_trigger_positions = NULL;
    t->hold_trigger_positions_count = 0;
    t->hold_trigger_on_release = false;
    t->hold_source = HT_HOLD_NONE;
    t->first_other_pressed_pos = -1;
    t->first_other_released_pos = -1;
    t->partner_is_combo_ambiguous = false;
    t->waiting_combo_grace = false;
    t->combo_grace_deadline = 0;
    t->passthrough_tap = false;
    t->pt_tap_active = false;
    t->pt_tap_layer = 0;
    t->combo_eligible  = false;
    t->combo_deadline  = 0;
    t->char_timeout_expired = false;
    t->resolution      = TRK_UNDECIDED;
}

static void output_kana(uint32_t kana_code, int64_t timestamp);
static void output_combo_result(uint32_t result, uint32_t position,
                                int64_t pressed_ts, int64_t invoke_ts);

static struct zmk_behavior_binding_event
tracker_event_at(const struct key_tracker *t, int64_t timestamp) {
    struct zmk_behavior_binding_event event = t->press_event;
    event.timestamp = timestamp;
    return event;
}

static void tracker_resolve_as_tap(struct key_tracker *t) {
    if (t == NULL || !t->in_use || t->resolution == TRK_HOLD) {
        return;
    }
    if (t->tapping_term_timer_inited) {
        k_work_cancel_delayable(&t->tapping_term_timer);
    }
    if (t->hold_commit_timer_inited) {
        k_work_cancel_delayable(&t->hold_commit_timer);
    }
    if (undecided_ht == t) {
        undecided_ht = NULL;
    }
    t->has_hold = false;
    t->waiting_combo_grace = false;
    t->combo_grace_deadline = 0;
    t->awaiting_hold_commit = false;
    t->hold_commit_ht_mask = 0;
    t->resolution = TRK_TAP_PENDING;
    record_last_tapped_pos_locked(t->position, t->pressed_ts);
}

static bool tracker_precedes(const struct key_tracker *a,
                             const struct key_tracker *b) {
    if (a->pressed_ts != b->pressed_ts) {
        return a->pressed_ts < b->pressed_ts;
    }
    return a->position < b->position;
}

/* A hold binding changes how subsequent key events are interpreted. Any
 * unresolved plain character that predates the hold-tap key therefore belongs
 * to the earlier typing roll and must be committed before the hold press. */
static void flush_trackers_before_as_kana_excluding(
    const struct key_tracker *boundary,
    const struct key_tracker *exclude) {
    for (;;) {
        struct key_tracker *oldest = NULL;
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *candidate = &sm.chars[i];
            if (!tracker_is_kana_active(candidate) || candidate == boundary ||
                candidate == exclude || candidate->has_hold ||
                !tracker_precedes(candidate, boundary)) {
                continue;
            }
            if (oldest == NULL || tracker_precedes(candidate, oldest)) {
                oldest = candidate;
            }
        }
        if (oldest == NULL) {
            return;
        }
        output_kana(oldest->kana[0], oldest->pressed_ts);
        tracker_free(oldest);
    }
}

static void flush_trackers_before_as_kana(const struct key_tracker *boundary) {
    flush_trackers_before_as_kana_excluding(boundary, NULL);
}

/* Spec 5.3: when a pending combo is split by a postfix thumb, every earlier
 * unresolved tracker (including undecided HT trackers) is committed as its
 * standalone face in logical press order. */
static void flush_unresolved_trackers_before_as_kana(
    const struct key_tracker *boundary) {
    for (;;) {
        struct key_tracker *oldest = NULL;
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *candidate = &sm.chars[i];
            if (!tracker_is_kana_active(candidate) || candidate == boundary ||
                !tracker_precedes(candidate, boundary)) {
                continue;
            }
            if (oldest == NULL || tracker_precedes(candidate, oldest)) {
                oldest = candidate;
            }
        }
        if (oldest == NULL) {
            return;
        }
        tracker_resolve_as_tap(oldest);
        output_kana(oldest->kana[0], oldest->pressed_ts);
        tracker_free(oldest);
    }
}

/** Release all TRK_HOLD-resolved hold bindings (and any active passthrough-tap
 * base bindings) and free those trackers. Used by every flush path that wipes
 * trackers en masse, so the HID modifier state cannot get stuck while a kana
 * flush emits romaji. */
static int release_held_trackers(int64_t timestamp) {
    int first_error = 0;
    uint32_t attempted_mask = 0;

    drain_actions_while_locked();

    for (;;) {
        int idx = -1;
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            if ((attempted_mask & (UINT32_C(1) << i)) == 0 &&
                sm.chars[i].in_use &&
                (sm.chars[i].resolution == TRK_HOLD || sm.chars[i].pt_tap_active)) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            break;
        }
        attempted_mask |= UINT32_C(1) << idx;

        struct key_tracker *t = &sm.chars[idx];
        uint32_t saved_pos = t->position;
        int64_t saved_ts = t->pressed_ts;
        bool is_pt_tap = t->pt_tap_active && t->resolution != TRK_HOLD;
        struct zmk_behavior_binding binding =
            is_pt_tap ? t->pt_tap_binding : t->hold_binding;
        struct zmk_behavior_binding_event ev = tracker_event_at(t, timestamp);
        if (is_pt_tap) {
            ev.layer = t->pt_tap_layer;
        }

        LOG_DBG("release_held_trackers: pos=%d pt_tap=%d", saved_pos, is_pt_tap ? 1 : 0);
        ENGINE_UNLOCK();
        int ret = is_pt_tap
                      ? chordis_binding_release_or_defer(&binding, ev)
                      : zmk_behavior_invoke_binding(&binding, ev, false);
        ENGINE_LOCK();

        if (!t->in_use || t->position != saved_pos ||
            t->pressed_ts != saved_ts) {
            continue;
        }
        if (is_pt_tap) {
            tracker_free(t);
            if (ret < 0 && first_error == 0) {
                first_error = ret;
            }
            continue;
        }
        if (t->resolution != TRK_HOLD) {
            continue;
        }
        if (ret < 0) {
            LOG_ERR("hold release failed during flush: pos=%d err=%d; retrying",
                    t->position, ret);
            t->hold_release_pending = true;
            t->hold_release_attempts = 0;
            k_work_reschedule(&t->tapping_term_timer, K_MSEC(10));
            if (first_error == 0) {
                first_error = ret;
            }
            continue;
        }
        tracker_free(t);
    }
    return first_error;
}

/** Find the oldest non-HT (plain) kana tracker, or NULL if none. */
static struct key_tracker *tracker_first_plain(void) {
    struct key_tracker *first = NULL;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *t = &sm.chars[i];
        if (tracker_is_kana_active(t) && !t->has_hold) {
            if (first == NULL || tracker_precedes(t, first)) {
                first = t;
            }
        }
    }
    return first;
}

/** Returns true if a plain (non-HT, non-HOLD) kana tracker already exists.
 * Used as a snapshot when creating a new HT tracker so post-roll presses
 * do not lone-promote to HOLD based solely on tapping_term. */
static bool tracker_has_prior_plain_before(
    const struct zmk_behavior_binding_event *event) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *t = &sm.chars[i];
        if (tracker_is_kana_active(t) && !t->has_hold &&
            (t->pressed_ts < event->timestamp ||
             (t->pressed_ts == event->timestamp &&
              t->position < event->position))) {
            return true;
        }
    }
    return false;
}

/** Returns true if this HT still has an older plain key physically held.
 * Older plain keys may still be represented by a live plain tracker, or they
 * may already have been emitted/freed while the physical switch remains down. */
static bool tracker_has_active_prior_plain_before(const struct key_tracker *ht) {
    if (!ht) return false;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!sm.char_slots[i].held ||
            sm.char_slots[i].position == ht->position ||
            sm.char_slots[i].pressed_ts > ht->pressed_ts ||
            (sm.char_slots[i].pressed_ts == ht->pressed_ts &&
             sm.char_slots[i].position >= ht->position)) {
            continue;
        }
        const struct key_tracker *t = tracker_find_by_position(sm.char_slots[i].position);
        if (t == NULL || (!t->has_hold && t->resolution != TRK_HOLD)) {
            return true;
        }
    }
    return false;
}

/* A prior-plain blocker may outlive the HT's tapping-term timer. When that
 * older physical key is finally released, re-arm every newly-unblocked HT at
 * its absolute deadline (or immediately if the deadline has already passed).
 * The blocked_by_prior_plain snapshot remains set so the older key can never
 * be reclassified as a post-press hold partner. */
static void reschedule_unblocked_prior_plain_holds(void) {
    int64_t now = k_uptime_get();

    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *t = &sm.chars[i];
        if (!t->in_use || !t->has_hold ||
            t->resolution != TRK_UNDECIDED ||
            !t->blocked_by_prior_plain ||
            !char_position_held(t->position) ||
            tracker_has_active_prior_plain_before(t)) {
            continue;
        }

        uint32_t delay_ms = t->tapping_term_deadline > now
                                ? (uint32_t)(t->tapping_term_deadline - now)
                                : 0;
        LOG_DBG("prior plain released: re-evaluate HT pos=%d in %dms",
                t->position, delay_ms);
        k_work_reschedule(&t->tapping_term_timer, K_MSEC(delay_ms));
    }
}

/** Clear all tracker slots. */
static void tracker_clear_all(void) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!sm.chars[i].hold_release_pending) {
            tracker_free(&sm.chars[i]);
        }
    }
}

/** Count active trackers. */
__attribute__((unused))
static int tracker_count(void) {
    int n = 0;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use) n++;
    }
    return n;
}

/** Count non-HOLD, non-passthrough-tap trackers — i.e. trackers still relevant
 *  to kana / combo resolution. */
static int tracker_count_active_chars(void) {
    int n = 0;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (tracker_is_kana_active(&sm.chars[i])) n++;
    }
    return n;
}

/* A failed hold press must not leave the engine believing a modifier is
 * active. Preserve any accompanying plain input as kana, but suppress the
 * failed hold-tap key itself. */
static void flush_plain_trackers_as_kana(void) {
    for (;;) {
        struct key_tracker *oldest = NULL;
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *candidate = &sm.chars[i];
            if (!tracker_is_kana_active(candidate) || candidate->has_hold) {
                continue;
            }
            if (oldest == NULL || tracker_precedes(candidate, oldest)) {
                oldest = candidate;
            }
        }
        if (oldest == NULL) {
            return;
        }
        output_kana(oldest->kana[0], oldest->pressed_ts);
        tracker_free(oldest);
    }
}

/**
 * Return the tracker with the Nth oldest pressed_ts among active kana trackers.
 * order=0 returns the oldest, order=1 the second oldest, etc. NULL if fewer
 * than (order+1) active trackers exist.
 */
static struct key_tracker *tracker_by_order(int order) {
    struct key_tracker *active[CHORDIS_MAX_TRACKERS];
    int n = 0;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (tracker_is_kana_active(&sm.chars[i])) {
            active[n++] = &sm.chars[i];
        }
    }
    if (order >= n) return NULL;
    /* Partial selection sort — small N, in-place */
    for (int s = 0; s <= order; s++) {
        int min = s;
        for (int j = s + 1; j < n; j++) {
            if (tracker_precedes(active[j], active[min])) min = j;
        }
        if (min != s) {
            struct key_tracker *tmp = active[s];
            active[s] = active[min];
            active[min] = tmp;
        }
    }
    return active[order];
}

static inline struct key_tracker *tracker_first(void)  { return tracker_by_order(0); }

/** Find an active tracker by position. */
static struct key_tracker *tracker_find_by_position(uint32_t position) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use && sm.chars[i].position == position) {
            return &sm.chars[i];
        }
    }
    return NULL;
}

/** Whether an unresolved tracker can accept this postfix thumb. */
static bool tracker_accepts_postfix_thumb(
    const struct key_tracker *candidate, int64_t thumb_timestamp) {
    if (!tracker_is_kana_active(candidate) ||
        candidate->awaiting_hold_commit) {
        return false;
    }

    int64_t elapsed = thumb_timestamp - candidate->pressed_ts;
    return elapsed >= 0 && elapsed < (int64_t)active_timing_locked()->timeout_ms;
}

/** Return the newest unresolved tracker which can accept this postfix thumb. */
static struct key_tracker *tracker_newest_for_postfix(int64_t thumb_timestamp) {
    struct key_tracker *newest = NULL;

    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *candidate = &sm.chars[i];
        if (!tracker_accepts_postfix_thumb(candidate, thumb_timestamp)) {
            continue;
        }
        if (newest == NULL || tracker_precedes(newest, candidate)) {
            newest = candidate;
        }
    }

    return newest;
}

static void buffered_interaction_set(
    struct key_tracker *tracker,
    uint32_t thumb_position,
    enum chordis_thumb_side side,
    int64_t thumb_ts,
    const struct zmk_behavior_binding *tap_binding,
    struct zmk_behavior_binding_event press_event) {
    sm.buffered_thumb_position = thumb_position;
    sm.buffered_thumb_side = side;
    sm.buffered_thumb_ts = thumb_ts;
    sm.buffered_thumb_tap_binding = *tap_binding;
    sm.buffered_thumb_press_event = press_event;
    sm.buffered_char_position = tracker->position;
    sm.has_buffered_char = true;
}

static void buffered_interaction_clear(void) {
    sm.has_buffered_char = false;
    sm.buffered_thumb_position = CHORDIS_NO_POSITION;
}

static struct key_tracker *buffered_interaction_tracker(void) {
    if (!sm.has_buffered_char) {
        return NULL;
    }
    return tracker_find_by_position(sm.buffered_char_position);
}

static bool tracker_is_buffered_interaction(
    const struct key_tracker *tracker) {
    return tracker != NULL && sm.has_buffered_char &&
           tracker->position == sm.buffered_char_position;
}

static void combo_pending_clear(void) {
    sm.combo_pending = false;
    sm.combo_pending_mask = 0;
    sm.combo_deadline = 0;
}

static void combo_pending_set(struct key_tracker *a, struct key_tracker *b) {
    if (a == NULL || b == NULL || a == b) {
        combo_pending_clear();
        return;
    }

    int a_index = (int)(a - sm.chars);
    int b_index = (int)(b - sm.chars);
    if (a_index < 0 || a_index >= CHORDIS_MAX_TRACKERS ||
        b_index < 0 || b_index >= CHORDIS_MAX_TRACKERS) {
        combo_pending_clear();
        return;
    }

    sm.combo_pending_mask = (1u << a_index) | (1u << b_index);
    sm.combo_pending = true;
    sm.combo_deadline =
        a->combo_deadline > b->combo_deadline
            ? a->combo_deadline
            : b->combo_deadline;
}

static bool combo_pending_get_pair(struct key_tracker **first,
                                   struct key_tracker **second) {
    struct key_tracker *pair[2] = {NULL, NULL};
    int count = 0;

    if (!sm.combo_pending) {
        return false;
    }

    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (!(sm.combo_pending_mask & (1u << i))) {
            continue;
        }
        if (!sm.chars[i].in_use || sm.chars[i].resolution == TRK_HOLD ||
            count >= 2) {
            combo_pending_clear();
            return false;
        }
        pair[count++] = &sm.chars[i];
    }

    if (count != 2) {
        combo_pending_clear();
        return false;
    }

    if (tracker_precedes(pair[1], pair[0])) {
        struct key_tracker *tmp = pair[0];
        pair[0] = pair[1];
        pair[1] = tmp;
    }

    *first = pair[0];
    *second = pair[1];
    return true;
}

static bool combo_pending_contains(const struct key_tracker *tracker) {
    if (!sm.combo_pending || tracker == NULL) {
        return false;
    }
    int index = (int)(tracker - sm.chars);
    return index >= 0 && index < CHORDIS_MAX_TRACKERS &&
           (sm.combo_pending_mask & (1u << index));
}

/* ── Character combo table ────────────────────────────────── */

/* ── Character combo table (Flash const in firmware; dynamic in host tests) ─ */

_Static_assert(sizeof(struct chordis_char_combo_entry) == 20,
               "chordis_char_combo_entry must remain 20 bytes in Flash");
_Static_assert(KANA_COUNT < CHORDIS_COMBO_BINDING_BASE,
               "KANA_COUNT overlaps CHORDIS_COMBO_BINDING_BASE");
_Static_assert(CHORDIS_COMBO_BINDING_BASE + CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS <=
                   CDIS_RAW_KEYCODE_THRESHOLD,
               "combo binding handles overlap CDIS_RAW_KEYCODE_THRESHOLD");

static const struct chordis_char_combo_entry *combo_table;
static int combo_count = 0;
static const struct zmk_behavior_binding *combo_bindings;
static uint32_t combo_binding_count = 0;

#ifdef CHORDIS_HOST_TEST
static struct chordis_char_combo_entry dyn_combo_table[CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS];
static struct zmk_behavior_binding dyn_combo_bindings[CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS];
#endif

static inline bool combo_entry_in_active_set_locked(const struct chordis_char_combo_entry *e) {
    return e->set_id < CHORDIS_MAX_COMBO_SETS &&
           ((active_combo_set_mask & (1u << e->set_id)) != 0u);
}

static inline bool is_combo_binding_result(uint32_t result) {
    return result >= CHORDIS_COMBO_BINDING_BASE &&
           result < CDIS_RAW_KEYCODE_THRESHOLD;
}

#define COMBO_MODE_BIT(m) (UINT8_C(1) << (m))
#define COMBO_UNSHIFTED_FACE0_MASK                                                                 \
    (COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ANY_FACE) |                                                \
     COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_UNSHIFTED_ONLY) |                                          \
     COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ACTIVE_FACE_ONLY))
#define COMBO_UNSHIFTED_ANY_MASK COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ANY_FACE)
#define COMBO_SHIFTED_BOTH_MASK                                                                    \
    (COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ANY_FACE) |                                                \
     COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ACTIVE_FACE_ONLY) |                                        \
     COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_SHIFTED_ONLY))
#define COMBO_SHIFTED_ANY_MASK                                                                     \
    (COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_ANY_FACE) |                                                \
     COMBO_MODE_BIT(CHORDIS_COMBO_MATCH_SHIFTED_ONLY))

static inline enum chordis_combo_match_mode
effective_combo_match_mode(uint8_t mode) {
    if (mode == CHORDIS_COMBO_MATCH_INHERIT) {
        return active_timing_locked()->default_combo_match_mode;
    }
    return (enum chordis_combo_match_mode)mode;
}

/* Precomputed bitmaps accelerating combo candidate checks, lookup, and
 * has_potential_chain(). Rebuilt lazily only when switching to a different
 * active layout or when tables change.
 *
 * In firmware builds, chordis_char_combo.c provides compile-time exact-sized
 * RAM arrays matching the actual enabled DT combo count so unused capacity
 * costs zero RAM. Host tests keep fixed dyn_* arrays for dynamic registration. */
#define CHORDIS_KANA_BM_WORDS  ((KANA_COUNT + 31) / 32)
#ifdef CHORDIS_HOST_TEST
#define CHORDIS_COMBO_BM_WORDS ((CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS + 31) / 32)
static uint32_t dyn_effective_combo_bm[CHORDIS_COMBO_BM_WORDS];
static uint32_t dyn_chain_stage1_combo_bm[CHORDIS_COMBO_BM_WORDS];
static uint32_t dyn_direct_triple_combo_bm[CHORDIS_COMBO_BM_WORDS];
static uint32_t *effective_combo_bm = dyn_effective_combo_bm;
static uint32_t *chain_stage1_combo_bm = dyn_chain_stage1_combo_bm;
static uint32_t *direct_triple_combo_bm = dyn_direct_triple_combo_bm;
static size_t combo_bm_words = CHORDIS_COMBO_BM_WORDS;
#else
static uint32_t *effective_combo_bm;
static uint32_t *chain_stage1_combo_bm;
static uint32_t *direct_triple_combo_bm;
static size_t combo_bm_words;
#endif
static uint32_t combo_candidate_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t unshifted_face0_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t unshifted_any_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t shifted_active_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t shifted_any_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t chain_stage2_face0_bm[CHORDIS_KANA_BM_WORDS];
static uint32_t chain_stage2_any_bm[CHORDIS_KANA_BM_WORDS];
static bool combo_has_ext_id;

static inline bool combo_entry_effective_locked(int idx) {
    return idx >= 0 && idx < combo_count &&
           effective_combo_bm != NULL &&
           (size_t)(idx >> 5) < combo_bm_words &&
           (effective_combo_bm[idx >> 5] & (UINT32_C(1) << (idx & 31))) != 0u;
}

static inline bool combo_keys_equal(const struct chordis_char_combo_entry *x,
                                    const struct chordis_char_combo_entry *y) {
    uint32_t xa = x->kana_a, xb = x->kana_b, xc = x->kana_c;
    uint32_t ya = y->kana_a, yb = y->kana_b, yc = y->kana_c;
    if ((xc == KANA_NONE) != (yc == KANA_NONE)) {
        return false;
    }
    if (xc == KANA_NONE) {
        return (xa == ya && xb == yb) || (xa == yb && xb == ya);
    }
    if (xa > xb) { uint32_t t = xa; xa = xb; xb = t; }
    if (xb > xc) { uint32_t t = xb; xb = xc; xc = t; }
    if (xa > xb) { uint32_t t = xa; xa = xb; xb = t; }
    if (ya > yb) { uint32_t t = ya; ya = yb; yb = t; }
    if (yb > yc) { uint32_t t = yb; yb = yc; yc = t; }
    if (ya > yb) { uint32_t t = ya; ya = yb; yb = t; }
    return xa == ya && xb == yb && xc == yc;
}

static inline void kana_bm_set(uint32_t *bm, uint32_t id) {
    if (id < KANA_COUNT) {
        bm[id >> 5] |= UINT32_C(1) << (id & 31);
    }
}

static inline bool kana_bm_test(const uint32_t *bm, uint32_t id) {
    return id < KANA_COUNT && (bm[id >> 5] & (UINT32_C(1) << (id & 31))) != 0;
}

static bool is_combo_candidate_linear(uint32_t kana_id, uint8_t mode_mask,
                                      bool include_triples) {
    if (kana_id == KANA_NONE || active_combo_set_mask == 0u) {
        return false;
    }
    for (int i = 0; i < combo_count; i++) {
        if (!combo_entry_effective_locked(i)) {
            continue;
        }
        bool is_triple = combo_table[i].kana_c != KANA_NONE;
        if (is_triple && !include_triples) {
            continue;
        }
        uint8_t mbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[i].match_mode));
        if ((mbit & mode_mask) == 0) {
            continue;
        }
        if (combo_table[i].kana_a == kana_id || combo_table[i].kana_b == kana_id ||
            (is_triple && combo_table[i].kana_c == kana_id)) {
            return true;
        }
    }
    return false;
}

static void ensure_combo_index_locked(void) {
    if (active_combo_set_mask == 0u) {
        return;
    }
    enum chordis_combo_match_mode cur_default_mode =
        active_timing_locked()->default_combo_match_mode;
    if (!combo_index_dirty &&
        indexed_layout_idx == active_layout_idx &&
        indexed_combo_set_mask == active_combo_set_mask &&
        indexed_default_match_mode == cur_default_mode) {
        return;
    }
    if (combo_bm_words > 0u) {
        size_t bm_bytes = combo_bm_words * sizeof(uint32_t);
        if (effective_combo_bm != NULL) {
            memset(effective_combo_bm, 0, bm_bytes);
        }
        if (chain_stage1_combo_bm != NULL) {
            memset(chain_stage1_combo_bm, 0, bm_bytes);
        }
        if (direct_triple_combo_bm != NULL) {
            memset(direct_triple_combo_bm, 0, bm_bytes);
        }
    }
    memset(combo_candidate_bm, 0, sizeof(combo_candidate_bm));
    memset(unshifted_face0_bm, 0, sizeof(unshifted_face0_bm));
    memset(unshifted_any_bm, 0, sizeof(unshifted_any_bm));
    memset(shifted_active_bm, 0, sizeof(shifted_active_bm));
    memset(shifted_any_bm, 0, sizeof(shifted_any_bm));
    memset(chain_stage2_face0_bm, 0, sizeof(chain_stage2_face0_bm));
    memset(chain_stage2_any_bm, 0, sizeof(chain_stage2_any_bm));
    memset(active_combo_set_rank, 0xFF, sizeof(active_combo_set_rank));
    combo_has_ext_id = false;

    if (combo_count == 0 || combo_table == NULL || combo_bm_words == 0u ||
        effective_combo_bm == NULL || chain_stage1_combo_bm == NULL ||
        direct_triple_combo_bm == NULL) {
        indexed_layout_idx = active_layout_idx;
        indexed_combo_set_mask = active_combo_set_mask;
        indexed_default_match_mode = cur_default_mode;
        combo_index_dirty = false;
#ifdef CHORDIS_HOST_TEST
        combo_index_rebuild_count++;
#endif
        return;
    }

    /* Populate per-set priority ranks (0 = highest priority). */
    uint8_t next_rank = 0;
    if (active_layout_idx >= 0 && (size_t)active_layout_idx < layout_count &&
        layout_table != NULL &&
        layout_table[active_layout_idx].combo_set_order != NULL &&
        layout_table[active_layout_idx].combo_set_count > 0u) {
        const uint8_t *order = layout_table[active_layout_idx].combo_set_order;
        uint8_t count = layout_table[active_layout_idx].combo_set_count;
        for (uint8_t i = 0; i < count; i++) {
            uint8_t sid = order[i];
            if (sid < CHORDIS_MAX_COMBO_SETS &&
                (active_combo_set_mask & (1u << sid)) != 0u &&
                active_combo_set_rank[sid] == UINT8_MAX) {
                active_combo_set_rank[sid] = next_rank++;
            }
        }
    }
    for (uint8_t sid = 0; sid < CHORDIS_MAX_COMBO_SETS; sid++) {
        if ((active_combo_set_mask & (1u << sid)) != 0u &&
            active_combo_set_rank[sid] == UINT8_MAX) {
            active_combo_set_rank[sid] = next_rank++;
        }
    }

    /* Pass 0: resolve per-layout combo-set priority and KANA_NONE cancellations.
     * For each unordered keys tuple (2-key or direct 3-key), only the
     * highest-priority active entry wins; if its result is KANA_NONE, the
     * tuple is completely suppressed on this layout. */
    for (int i = 0; i < combo_count; i++) {
        const struct chordis_char_combo_entry *ei = &combo_table[i];
        if (!combo_entry_in_active_set_locked(ei) || ei->result == KANA_NONE) {
            continue;
        }
        uint8_t ri = active_combo_set_rank[ei->set_id];
        bool shadowed = false;
        for (int j = 0; j < combo_count; j++) {
            if (j == i) {
                continue;
            }
            const struct chordis_char_combo_entry *ej = &combo_table[j];
            if (!combo_entry_in_active_set_locked(ej)) {
                continue;
            }
            uint8_t rj = active_combo_set_rank[ej->set_id];
            if (rj > ri || (rj == ri && j > i)) {
                continue;
            }
            if (combo_keys_equal(ei, ej)) {
                shadowed = true;
                break;
            }
        }
        if (!shadowed) {
            effective_combo_bm[i >> 5] |= UINT32_C(1) << (i & 31);
        }
    }

    /* Pass 1: index effective 2-key combos first so pass 2 chain detection only
     * links effective 2-key combos (not direct 3-key or shadowed/cancelled ones). */
    for (int i = 0; i < combo_count; i++) {
        if (!combo_entry_effective_locked(i)) {
            continue;
        }
        uint32_t ca = combo_table[i].kana_a;
        uint32_t cb = combo_table[i].kana_b;
        uint32_t cc = combo_table[i].kana_c;
        uint32_t cr = combo_table[i].result;
        if (ca >= KANA_COUNT || cb >= KANA_COUNT || cc >= KANA_COUNT ||
            (!is_combo_binding_result(cr) && cr >= KANA_COUNT)) {
            combo_has_ext_id = true;
        }
        if (cc != KANA_NONE) {
            continue;
        }
        uint8_t mbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[i].match_mode));
        kana_bm_set(combo_candidate_bm, ca);
        kana_bm_set(combo_candidate_bm, cb);
        if ((mbit & COMBO_UNSHIFTED_FACE0_MASK) != 0) {
            kana_bm_set(unshifted_face0_bm, ca);
            kana_bm_set(unshifted_face0_bm, cb);
        }
        if ((mbit & COMBO_UNSHIFTED_ANY_MASK) != 0) {
            kana_bm_set(unshifted_any_bm, ca);
            kana_bm_set(unshifted_any_bm, cb);
        }
        if ((mbit & COMBO_SHIFTED_BOTH_MASK) != 0) {
            kana_bm_set(shifted_active_bm, ca);
            kana_bm_set(shifted_active_bm, cb);
        }
        if ((mbit & COMBO_SHIFTED_ANY_MASK) != 0) {
            kana_bm_set(shifted_any_bm, ca);
            kana_bm_set(shifted_any_bm, cb);
        }
    }

    /* Pass 2: index 2-stage chain combos (effective 2-key + effective 2-key). */
    for (int c = 0; c < combo_count; c++) {
        if (!combo_entry_effective_locked(c)) {
            continue;
        }
        if (combo_table[c].kana_c != KANA_NONE) {
            continue;
        }
        uint8_t cmbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[c].match_mode));
        if ((cmbit & COMBO_UNSHIFTED_FACE0_MASK) == 0) {
            continue;
        }
        uint32_t cr = combo_table[c].result;
        if (is_combo_binding_result(cr)) {
            continue;
        }
        bool cr_chains = cr < KANA_COUNT
                             ? kana_bm_test(unshifted_face0_bm, cr)
                             : is_combo_candidate_linear(cr, COMBO_UNSHIFTED_FACE0_MASK, false);
        if (!cr_chains) {
            continue;
        }
        chain_stage1_combo_bm[c >> 5] |= UINT32_C(1) << (c & 31);
        for (int d = 0; d < combo_count; d++) {
            if (!combo_entry_effective_locked(d)) {
                continue;
            }
            if (combo_table[d].kana_c != KANA_NONE) {
                continue;
            }
            uint8_t dmbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[d].match_mode));
            if ((dmbit & COMBO_UNSHIFTED_FACE0_MASK) == 0) {
                continue;
            }
            uint32_t partner = KANA_NONE;
            if (combo_table[d].kana_a == cr) {
                partner = combo_table[d].kana_b;
            } else if (combo_table[d].kana_b == cr) {
                partner = combo_table[d].kana_a;
            }
            if (partner == KANA_NONE) {
                continue;
            }
            kana_bm_set(chain_stage2_face0_bm, partner);
            if ((dmbit & COMBO_UNSHIFTED_ANY_MASK) != 0) {
                kana_bm_set(chain_stage2_any_bm, partner);
            }
        }
    }

    /* Pass 3: index effective direct 3-key combos (unshifted CHAR_WAIT only). */
    for (int i = 0; i < combo_count; i++) {
        if (!combo_entry_effective_locked(i)) {
            continue;
        }
        if (combo_table[i].kana_c == KANA_NONE) {
            continue;
        }
        uint8_t mbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[i].match_mode));
        if ((mbit & COMBO_UNSHIFTED_FACE0_MASK) == 0) {
            continue;
        }
        uint32_t ca = combo_table[i].kana_a;
        uint32_t cb = combo_table[i].kana_b;
        uint32_t cc = combo_table[i].kana_c;
        direct_triple_combo_bm[i >> 5] |= UINT32_C(1) << (i & 31);
        kana_bm_set(unshifted_face0_bm, ca);
        kana_bm_set(unshifted_face0_bm, cb);
        kana_bm_set(unshifted_face0_bm, cc);
        if ((mbit & COMBO_UNSHIFTED_ANY_MASK) != 0) {
            kana_bm_set(unshifted_any_bm, ca);
            kana_bm_set(unshifted_any_bm, cb);
            kana_bm_set(unshifted_any_bm, cc);
        }
    }

    indexed_layout_idx = active_layout_idx;
    indexed_combo_set_mask = active_combo_set_mask;
    indexed_default_match_mode = cur_default_mode;
    combo_index_dirty = false;
#ifdef CHORDIS_HOST_TEST
    combo_index_rebuild_count++;
#endif
}

void chordis_set_static_char_combos(
    const struct chordis_char_combo_entry *combos, size_t count,
    const struct zmk_behavior_binding *bindings, size_t binding_count,
    uint32_t *effective_bm, uint32_t *chain_stage1_bm,
    uint32_t *direct_triple_bm, size_t bm_words) {
    ENGINE_LOCK();
    if (count > (size_t)CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS) {
        LOG_ERR("static char combo count %u exceeds max %d",
                (unsigned)count, CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS);
        count = (size_t)CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS;
    }
    if (count > 0u) {
        if (effective_bm == NULL || chain_stage1_bm == NULL ||
            direct_triple_bm == NULL || bm_words == 0u) {
            LOG_ERR("static char combo bitmaps missing for %u combos", (unsigned)count);
            count = 0u;
            bm_words = 0u;
        } else {
            size_t max_bm_entries = bm_words * 32u;
            if (count > max_bm_entries) {
                LOG_ERR("static char combo count %u exceeds bitmap capacity %u",
                        (unsigned)count, (unsigned)max_bm_entries);
                count = max_bm_entries;
            }
        }
    }
    if (binding_count > (size_t)CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS) {
        LOG_ERR("static char combo binding count %u exceeds max %d",
                (unsigned)binding_count, CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS);
        binding_count = (size_t)CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS;
    }
    combo_table = combos;
    combo_count = (int)count;
    combo_bindings = bindings;
    combo_binding_count = (uint32_t)binding_count;
    effective_combo_bm = effective_bm;
    chain_stage1_combo_bm = chain_stage1_bm;
    direct_triple_combo_bm = direct_triple_bm;
    combo_bm_words = bm_words;
    invalidate_combo_index_locked();
    ENGINE_UNLOCK();
}

void chordis_set_static_layouts(const struct chordis_layout_config *layouts,
                                size_t count) {
    ENGINE_LOCK();
    if (count > (size_t)CHORDIS_MAX_LAYOUTS) {
        LOG_ERR("static layout count %u exceeds max %d",
                (unsigned)count, CHORDIS_MAX_LAYOUTS);
        count = (size_t)CHORDIS_MAX_LAYOUTS;
    }
    layout_table = layouts;
    layout_count = count;
#ifdef CHORDIS_HOST_TEST
    static_layout_table = layouts;
    static_layout_count = count;
#endif
    apply_layout_for_layer_locked(chordis_active_layer);
    invalidate_combo_index_locked();
    ENGINE_UNLOCK();
}

#ifdef CHORDIS_HOST_TEST
static void ensure_dyn_combo_storage_locked(void) {
    if (combo_table != dyn_combo_table) {
        if (combo_table != NULL && combo_count > 0) {
            memcpy(dyn_combo_table, combo_table,
                   (size_t)combo_count * sizeof(dyn_combo_table[0]));
        }
        combo_table = dyn_combo_table;
    }
    if (combo_bindings != dyn_combo_bindings) {
        if (combo_bindings != NULL && combo_binding_count > 0) {
            memcpy(dyn_combo_bindings, combo_bindings,
                   (size_t)combo_binding_count * sizeof(dyn_combo_bindings[0]));
        }
        combo_bindings = dyn_combo_bindings;
    }
    effective_combo_bm = dyn_effective_combo_bm;
    chain_stage1_combo_bm = dyn_chain_stage1_combo_bm;
    direct_triple_combo_bm = dyn_direct_triple_combo_bm;
    combo_bm_words = CHORDIS_COMBO_BM_WORDS;
}

void chordis_register_char_combo3_in_set(uint8_t set_id,
                                         uint32_t kana_a, uint32_t kana_b,
                                         uint32_t kana_c, uint32_t result,
                                         enum chordis_combo_match_mode match_mode) {
    if (set_id >= CHORDIS_MAX_COMBO_SETS) {
        LOG_ERR("combo set_id %u exceeds max %d", set_id, CHORDIS_MAX_COMBO_SETS);
        return;
    }
    ENGINE_LOCK();
    ensure_dyn_combo_storage_locked();
    if (combo_count >= CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS) {
        LOG_WRN("char combo table full (%d)", CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS);
        ENGINE_UNLOCK();
        return;
    }
    dyn_combo_table[combo_count].kana_a = kana_a;
    dyn_combo_table[combo_count].kana_b = kana_b;
    dyn_combo_table[combo_count].kana_c = kana_c;
    dyn_combo_table[combo_count].result = result;
    dyn_combo_table[combo_count].match_mode = (uint8_t)match_mode;
    dyn_combo_table[combo_count].set_id = set_id;
    combo_count++;
    invalidate_combo_index_locked();
    LOG_DBG("registered char combo: set=%u %d + %d (+ %d) → %d mode=%d (total=%d)",
            set_id, kana_a, kana_b, kana_c, result, match_mode, combo_count);
    ENGINE_UNLOCK();
}

void chordis_register_char_combo3_with_mode(uint32_t kana_a, uint32_t kana_b,
                                            uint32_t kana_c, uint32_t result,
                                            enum chordis_combo_match_mode match_mode) {
    chordis_register_char_combo3_in_set(0, kana_a, kana_b, kana_c, result, match_mode);
}

void chordis_register_char_combo3(uint32_t kana_a, uint32_t kana_b,
                                  uint32_t kana_c, uint32_t result) {
    chordis_register_char_combo3_in_set(0, kana_a, kana_b, kana_c, result,
                                        CHORDIS_COMBO_MATCH_INHERIT);
}

void chordis_register_char_combo_with_mode(uint32_t kana_a, uint32_t kana_b,
                                           uint32_t result,
                                           enum chordis_combo_match_mode match_mode) {
    chordis_register_char_combo3_in_set(0, kana_a, kana_b, KANA_NONE, result,
                                        match_mode);
}

void chordis_register_char_combo(uint32_t kana_a, uint32_t kana_b, uint32_t result) {
    chordis_register_char_combo3_in_set(0, kana_a, kana_b, KANA_NONE, result,
                                        CHORDIS_COMBO_MATCH_INHERIT);
}

void chordis_register_char_combo3_binding_in_set(
    uint8_t set_id,
    uint32_t kana_a, uint32_t kana_b, uint32_t kana_c,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode) {
    if (binding == NULL || binding->behavior_dev == NULL) {
        LOG_ERR("char combo binding is NULL");
        return;
    }
    if (set_id >= CHORDIS_MAX_COMBO_SETS) {
        LOG_ERR("combo set_id %u exceeds max %d", set_id, CHORDIS_MAX_COMBO_SETS);
        return;
    }
    ENGINE_LOCK();
    ensure_dyn_combo_storage_locked();
    if (combo_count >= CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS) {
        LOG_WRN("char combo table full (%d)", CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS);
        ENGINE_UNLOCK();
        return;
    }
    if (combo_binding_count >= CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS) {
        LOG_WRN("char combo binding table full (%d)",
                CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS);
        ENGINE_UNLOCK();
        return;
    }
    uint32_t bidx = combo_binding_count++;
    dyn_combo_bindings[bidx] = *binding;
    uint32_t handle = CHORDIS_COMBO_BINDING_BASE + bidx;
    dyn_combo_table[combo_count].kana_a = kana_a;
    dyn_combo_table[combo_count].kana_b = kana_b;
    dyn_combo_table[combo_count].kana_c = kana_c;
    dyn_combo_table[combo_count].result = handle;
    dyn_combo_table[combo_count].match_mode = (uint8_t)match_mode;
    dyn_combo_table[combo_count].set_id = set_id;
    combo_count++;
    invalidate_combo_index_locked();
    LOG_DBG("registered char combo binding: set=%u %d + %d (+ %d) -> %s(%u) mode=%d (total=%d)",
            set_id, kana_a, kana_b, kana_c, binding->behavior_dev, binding->param1,
            match_mode, combo_count);
    ENGINE_UNLOCK();
}

void chordis_register_char_combo3_binding_with_mode(
    uint32_t kana_a, uint32_t kana_b, uint32_t kana_c,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode) {
    chordis_register_char_combo3_binding_in_set(0, kana_a, kana_b, kana_c,
                                                binding, match_mode);
}

void chordis_register_char_combo_binding_with_mode(
    uint32_t kana_a, uint32_t kana_b,
    const struct zmk_behavior_binding *binding,
    enum chordis_combo_match_mode match_mode) {
    chordis_register_char_combo3_binding_with_mode(kana_a, kana_b, KANA_NONE,
                                                   binding, match_mode);
}

void chordis_register_char_combo_binding(
    uint32_t kana_a, uint32_t kana_b,
    const struct zmk_behavior_binding *binding) {
    chordis_register_char_combo3_binding_with_mode(kana_a, kana_b, KANA_NONE,
                                                   binding,
                                                   CHORDIS_COMBO_MATCH_INHERIT);
}
#endif /* CHORDIS_HOST_TEST */

static bool is_combo_candidate(uint32_t kana_id) {
    if (kana_id == KANA_NONE || combo_count == 0 || active_combo_set_mask == 0u) {
        return false;
    }
    ensure_combo_index_locked();
    if (kana_id < KANA_COUNT) {
        return kana_bm_test(combo_candidate_bm, kana_id);
    }
    if (!combo_has_ext_id) {
        return false;
    }
    return is_combo_candidate_linear(kana_id, 0xFF, false);
}

static bool kana_matches_bm_or_ext(uint32_t id, const uint32_t *bm, uint8_t mode_mask,
                                   bool include_triples) {
    if (id == KANA_NONE) {
        return false;
    }
    if (id < KANA_COUNT) {
        return kana_bm_test(bm, id);
    }
    if (!combo_has_ext_id) {
        return false;
    }
    return is_combo_candidate_linear(id, mode_mask, include_triples);
}

static uint32_t lookup_char_combo_modes(uint32_t kana_a, uint32_t kana_b,
                                        uint8_t mode_mask) {
    if (!is_combo_candidate(kana_a) || !is_combo_candidate(kana_b) ||
        effective_combo_bm == NULL) {
        return KANA_NONE;
    }
    for (size_t w = 0; w < combo_bm_words; w++) {
        uint32_t word = effective_combo_bm[w];
        while (word != 0) {
            int bit = __builtin_ctz(word);
            word &= word - 1;
            int i = (int)(w << 5) + bit;
            if (i >= combo_count) {
                break;
            }
            if (combo_table[i].kana_c != KANA_NONE) {
                continue;
            }
            uint8_t mbit = COMBO_MODE_BIT(effective_combo_match_mode(combo_table[i].match_mode));
            if ((mbit & mode_mask) == 0) {
                continue;
            }
            if ((combo_table[i].kana_a == kana_a && combo_table[i].kana_b == kana_b) ||
                (combo_table[i].kana_a == kana_b && combo_table[i].kana_b == kana_a)) {
                return combo_table[i].result;
            }
        }
    }
    return KANA_NONE;
}

static bool is_unshifted_combo_candidate(const uint32_t kana[CHORDIS_KANA_SLOTS]) {
    if (combo_count == 0 || active_combo_set_mask == 0u) {
        return false;
    }
    ensure_combo_index_locked();
    if (kana_matches_bm_or_ext(kana[0], unshifted_face0_bm,
                               COMBO_UNSHIFTED_FACE0_MASK, true)) {
        return true;
    }
    for (int i = 1; i < CHORDIS_KANA_SLOTS; i++) {
        if (kana_matches_bm_or_ext(kana[i], unshifted_any_bm,
                                   COMBO_UNSHIFTED_ANY_MASK, true)) {
            return true;
        }
    }
    return false;
}

static bool is_shifted_combo_candidate(const uint32_t kana[CHORDIS_KANA_SLOTS],
                                       enum chordis_thumb_side side) {
    if (combo_count == 0 || active_combo_set_mask == 0u) {
        return false;
    }
    ensure_combo_index_locked();
    int idx = side + 1;
    if (kana_matches_bm_or_ext(kana[idx], shifted_active_bm,
                               COMBO_SHIFTED_BOTH_MASK, false)) {
        return true;
    }
    for (int i = 0; i < CHORDIS_KANA_SLOTS; i++) {
        if (kana_matches_bm_or_ext(kana[i], shifted_any_bm,
                                   COMBO_SHIFTED_ANY_MASK, false)) {
            return true;
        }
    }
    return false;
}

static bool any_face_is_stage2_partner(const uint32_t kana[CHORDIS_KANA_SLOTS]) {
    if (kana[0] != KANA_NONE) {
        if (kana[0] < KANA_COUNT) {
            if (kana_bm_test(chain_stage2_face0_bm, kana[0])) {
                return true;
            }
        } else if (combo_has_ext_id) {
            return true;
        }
    }
    for (int i = 1; i < CHORDIS_KANA_SLOTS; i++) {
        uint32_t id = kana[i];
        if (id == KANA_NONE) {
            continue;
        }
        if (id < KANA_COUNT) {
            if (kana_bm_test(chain_stage2_any_bm, id)) {
                return true;
            }
        } else if (combo_has_ext_id) {
            return true;
        }
    }
    return false;
}

static uint32_t lookup_chain_stage2_unshifted(
    uint32_t inter, const uint32_t key3[CHORDIS_KANA_SLOTS]) {
    if (is_combo_binding_result(inter)) {
        return KANA_NONE;
    }
    for (int k = 0; k < CHORDIS_KANA_SLOTS; k++) {
        if (key3[k] == KANA_NONE) {
            continue;
        }
        uint8_t mask = (k == 0) ? COMBO_UNSHIFTED_FACE0_MASK : COMBO_UNSHIFTED_ANY_MASK;
        uint32_t res = lookup_char_combo_modes(inter, key3[k], mask);
        if (res != KANA_NONE) {
            return res;
        }
    }
    return KANA_NONE;
}

static uint8_t triple_key_operand_mask(const uint32_t key[CHORDIS_KANA_SLOTS],
                                       uint32_t ca, uint32_t cb, uint32_t cc,
                                       int slot_limit) {
    uint8_t mask = 0;
    for (int i = 0; i < slot_limit; i++) {
        uint32_t id = key[i];
        if (id == KANA_NONE) {
            continue;
        }
        if (id == ca) {
            mask |= 1u << 0;
        }
        if (id == cb) {
            mask |= 1u << 1;
        }
        if (id == cc) {
            mask |= 1u << 2;
        }
    }
    return mask;
}

static uint32_t lookup_direct_triple(const uint32_t k1[CHORDIS_KANA_SLOTS],
                                     const uint32_t k2[CHORDIS_KANA_SLOTS],
                                     const uint32_t k3[CHORDIS_KANA_SLOTS]) {
    if (combo_count == 0 || active_combo_set_mask == 0u) {
        return KANA_NONE;
    }
    ensure_combo_index_locked();

    uint32_t best_result = KANA_NONE;
    uint8_t best_rank = UINT8_MAX;
    int best_idx = INT32_MAX;

    if (direct_triple_combo_bm == NULL) {
        return KANA_NONE;
    }

    for (size_t w = 0; w < combo_bm_words; w++) {
        uint32_t word = direct_triple_combo_bm[w];
        while (word != 0) {
            int bit = __builtin_ctz(word);
            word &= word - 1;
            int c = (int)(w << 5) + bit;
            if (c >= combo_count) {
                break;
            }
            uint8_t rank = active_combo_set_rank[combo_table[c].set_id];
            if (rank > best_rank || (rank == best_rank && c > best_idx)) {
                continue;
            }
            int slot_limit =
                (effective_combo_match_mode(combo_table[c].match_mode) ==
                 CHORDIS_COMBO_MATCH_ANY_FACE)
                    ? CHORDIS_KANA_SLOTS
                    : 1;
            uint32_t ca = combo_table[c].kana_a;
            uint32_t cb = combo_table[c].kana_b;
            uint32_t cc = combo_table[c].kana_c;
            uint8_t m1 = triple_key_operand_mask(k1, ca, cb, cc, slot_limit);
            if (m1 == 0) {
                continue;
            }
            uint8_t m2 = triple_key_operand_mask(k2, ca, cb, cc, slot_limit);
            if (m2 == 0) {
                continue;
            }
            uint8_t m3 = triple_key_operand_mask(k3, ca, cb, cc, slot_limit);
            if (m3 == 0) {
                continue;
            }
            if (((m1 & 1u) &&
                 (((m2 & 2u) && (m3 & 4u)) || ((m2 & 4u) && (m3 & 2u)))) ||
                ((m1 & 2u) &&
                 (((m2 & 1u) && (m3 & 4u)) || ((m2 & 4u) && (m3 & 1u)))) ||
                ((m1 & 4u) &&
                 (((m2 & 1u) && (m3 & 2u)) || ((m2 & 2u) && (m3 & 1u))))) {
                best_result = combo_table[c].result;
                best_rank = rank;
                best_idx = c;
            }
        }
    }
    return best_result;
}

static bool has_potential_chain(const uint32_t a[CHORDIS_KANA_SLOTS],
                                const uint32_t b[CHORDIS_KANA_SLOTS]) {
    if (combo_count == 0 || active_combo_set_mask == 0u) {
        return false;
    }
    ensure_combo_index_locked();

    if (chain_stage1_combo_bm == NULL || direct_triple_combo_bm == NULL) {
        return false;
    }

    bool a_stage2 = any_face_is_stage2_partner(a);
    bool b_stage2 = any_face_is_stage2_partner(b);
    if (a_stage2 || b_stage2) {
        for (size_t w = 0; w < combo_bm_words; w++) {
            uint32_t word = chain_stage1_combo_bm[w];
            while (word != 0) {
                int bit = __builtin_ctz(word);
                word &= word - 1;
                int c = (int)(w << 5) + bit;
                if (c >= combo_count) {
                    break;
                }

                uint32_t ca = combo_table[c].kana_a;
                uint32_t cb = combo_table[c].kana_b;
                uint32_t cr = combo_table[c].result;
                int slot_limit =
                    (effective_combo_match_mode(combo_table[c].match_mode) ==
                     CHORDIS_COMBO_MATCH_ANY_FACE)
                        ? CHORDIS_KANA_SLOTS
                        : 1;

                if (b_stage2) {
                    bool a_in = false;
                    for (int i = 0; i < slot_limit && !a_in; i++) {
                        if (a[i] != KANA_NONE && (a[i] == ca || a[i] == cb)) {
                            a_in = true;
                        }
                    }
                    if (a_in && lookup_chain_stage2_unshifted(cr, b) != KANA_NONE) {
                        return true;
                    }
                }

                if (a_stage2) {
                    bool b_in = false;
                    for (int i = 0; i < slot_limit && !b_in; i++) {
                        if (b[i] != KANA_NONE && (b[i] == ca || b[i] == cb)) {
                            b_in = true;
                        }
                    }
                    if (b_in && lookup_chain_stage2_unshifted(cr, a) != KANA_NONE) {
                        return true;
                    }
                }
            }
        }
    }

    for (size_t w = 0; w < combo_bm_words; w++) {
        uint32_t word = direct_triple_combo_bm[w];
        while (word != 0) {
            int bit = __builtin_ctz(word);
            word &= word - 1;
            int c = (int)(w << 5) + bit;
            if (c >= combo_count) {
                break;
            }

            int slot_limit =
                (effective_combo_match_mode(combo_table[c].match_mode) ==
                 CHORDIS_COMBO_MATCH_ANY_FACE)
                    ? CHORDIS_KANA_SLOTS
                    : 1;
            uint8_t ma = triple_key_operand_mask(a, combo_table[c].kana_a,
                                                 combo_table[c].kana_b,
                                                 combo_table[c].kana_c,
                                                 slot_limit);
            if (ma == 0) {
                continue;
            }
            uint8_t mb = triple_key_operand_mask(b, combo_table[c].kana_a,
                                                 combo_table[c].kana_b,
                                                 combo_table[c].kana_c,
                                                 slot_limit);
            uint8_t combined = ma | mb;
            if (mb != 0 && (combined & (combined - 1u)) != 0) {
                return true;
            }
        }
    }
    return false;
}

static bool combo_pair_can_extend_to_triple_locked(
    const uint32_t a[CHORDIS_KANA_SLOTS],
    const uint32_t b[CHORDIS_KANA_SLOTS],
    uint32_t direct_result) {
    if (combo_count == 0 || active_combo_set_mask == 0u) {
        return false;
    }
    ensure_combo_index_locked();

    if (direct_result != KANA_NONE && !is_combo_binding_result(direct_result) &&
        kana_matches_bm_or_ext(direct_result, unshifted_face0_bm,
                               COMBO_UNSHIFTED_FACE0_MASK, false)) {
        return true;
    }
    return has_potential_chain(a, b);
}

static uint32_t lookup_any_combo(const uint32_t kana_a[CHORDIS_KANA_SLOTS],
                                 const uint32_t kana_b[CHORDIS_KANA_SLOTS]) {
    for (int i = 0; i < CHORDIS_KANA_SLOTS; i++) {
        if (kana_a[i] == KANA_NONE) continue;
        for (int j = 0; j < CHORDIS_KANA_SLOTS; j++) {
            if (kana_b[j] == KANA_NONE) continue;
            uint8_t mask = (i == 0 && j == 0)
                               ? COMBO_UNSHIFTED_FACE0_MASK
                               : COMBO_UNSHIFTED_ANY_MASK;
            uint32_t result = lookup_char_combo_modes(kana_a[i], kana_b[j], mask);
            if (result != KANA_NONE) return result;
        }
    }
    return KANA_NONE;
}

static bool combo_gap_within_limit(int64_t earlier_ts, int64_t later_ts) {
    uint32_t max_gap = active_timing_locked()->combo_max_gap_ms;
    if (max_gap == 0) {
        return true;
    }
    return (later_ts - earlier_ts) <= (int64_t)max_gap;
}

static int combo_crossing_rollover_reason(int64_t t1_pressed, int64_t t2_pressed,
                                          int64_t t1_released) {
    const struct chordis_timing_config *cfg = active_timing_locked();
    int64_t t1_gap = t2_pressed - t1_pressed;
    int64_t t2_overlap = t1_released - t2_pressed;
    if (t1_gap < 0) {
        t1_gap = 0;
    }
    if (t2_overlap < 0) {
        t2_overlap = 0;
    }
    if (cfg->combo_sequential_min_overlap_ms > 0 &&
        t2_overlap < (int64_t)cfg->combo_sequential_min_overlap_ms) {
        return (int)CHORDIS_TRACE_ROLLOVER_MIN_OVERLAP;
    }
    if (cfg->combo_sequential_ratio_threshold > 0 &&
        t1_gap > t2_overlap * (int64_t)cfg->combo_sequential_ratio_threshold) {
        return (int)CHORDIS_TRACE_ROLLOVER_RATIO;
    }
    return -1;
}

/* Find the temporally closest active tracker that can pair with the incoming
 * key. This is deliberately not tracker_first(): multi-HT rolls may leave
 * several independent undecided trackers in the table. */
static struct key_tracker *tracker_newest_matching(
    const uint32_t incoming[CHORDIS_KANA_SLOTS], bool potential_chain,
    int64_t incoming_timestamp, uint32_t *combo_result) {
    struct key_tracker *best = NULL;
    uint32_t best_result = KANA_NONE;

    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *candidate = &sm.chars[i];
        if (!tracker_is_kana_active(candidate) ||
            !candidate->combo_eligible ||
            incoming_timestamp >= candidate->combo_deadline ||
            !combo_gap_within_limit(candidate->pressed_ts, incoming_timestamp)) {
            continue;
        }
        uint32_t result = lookup_any_combo(candidate->kana, incoming);
        bool matches = potential_chain
                           ? (result == KANA_NONE &&
                              has_potential_chain(candidate->kana, incoming))
                           : (result != KANA_NONE);
        if (!matches) {
            continue;
        }
        if (best == NULL || tracker_precedes(best, candidate)) {
            best = candidate;
            best_result = result;
        }
    }

    if (combo_result != NULL) {
        *combo_result = best_result;
    }
    return best;
}

/**
 * Look up a shifted combo. The active shift face is prioritised, but
 * ALL kana slots of both characters are searched because the two keys
 * may contribute kana from different shift faces (e.g. じょ = ZI from
 * dakuten face of し + YO from center-shift face of る).
 *
 * Priority:
 *   1. shifted_a + shifted_b      (both current shift faces, order-independent)
 *   2. shifted_a + any face of b  (e.g. じ + よ → じょ)
 *   3. any face of a + shifted_b
 *   4. any remaining combination  (fallback via lookup_any_combo)
 */
static uint32_t lookup_shifted_combo(const uint32_t kana_a[CHORDIS_KANA_SLOTS],
                                     const uint32_t kana_b[CHORDIS_KANA_SLOTS],
                                     enum chordis_thumb_side side) {
    int idx = side + 1;
    uint32_t sa = kana_a[idx];
    uint32_t sb = kana_b[idx];
    uint32_t result;

    /* Priority 1: shifted_a + shifted_b (commutative; also accepts active-face-only) */
    if (sa != KANA_NONE && sb != KANA_NONE) {
        result = lookup_char_combo_modes(sa, sb, COMBO_SHIFTED_BOTH_MASK);
        if (result != KANA_NONE) return result;
    }

    /* Priority 2: shifted_a + any face of b */
    if (sa != KANA_NONE) {
        for (int j = 0; j < CHORDIS_KANA_SLOTS; j++) {
            if (kana_b[j] != KANA_NONE) {
                result = lookup_char_combo_modes(sa, kana_b[j], COMBO_SHIFTED_ANY_MASK);
                if (result != KANA_NONE) return result;
            }
        }
    }

    /* Priority 3: any face of a + shifted_b */
    if (sb != KANA_NONE) {
        for (int i = 0; i < CHORDIS_KANA_SLOTS; i++) {
            if (kana_a[i] != KANA_NONE) {
                result = lookup_char_combo_modes(kana_a[i], sb, COMBO_SHIFTED_ANY_MASK);
                if (result != KANA_NONE) return result;
            }
        }
    }

    /* Priority 4: any combination (any-face or shifted-only) */
    for (int i = 0; i < CHORDIS_KANA_SLOTS; i++) {
        if (kana_a[i] == KANA_NONE) continue;
        for (int j = 0; j < CHORDIS_KANA_SLOTS; j++) {
            if (kana_b[j] == KANA_NONE) continue;
            result = lookup_char_combo_modes(kana_a[i], kana_b[j], COMBO_SHIFTED_ANY_MASK);
            if (result != KANA_NONE) return result;
        }
    }
    return KANA_NONE;
}

/* ── Timing trace helpers (lock-free, noinline to keep caller stacks small) ─ */

static inline uint8_t trace_layer_u8(void) {
    return (chordis_active_layer > 0 && chordis_active_layer < 255)
               ? (uint8_t)chordis_active_layer
               : 0u;
}

static __attribute__((noinline)) void trace_combo_commit_locked(
    uint8_t outcome_flags, int64_t val1_ms, int64_t val2_ms,
    uint32_t pos1, uint32_t pos2, uint32_t kana1, uint32_t kana2,
    uint32_t result, uint8_t aux) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO)) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    uint32_t limit = (cfg->combo_max_gap_ms > 0) ? cfg->combo_max_gap_ms
                                                 : cfg->combo_timeout_ms;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_COMMIT,
        .outcome = outcome_flags,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(val1_ms),
        .val2_ms = (val2_ms < 0) ? CHORDIS_TRACE_MS_NA
                                 : chordis_trace_clamp_ms(val2_ms),
        .limit_ms = chordis_trace_clamp_ms((int64_t)limit),
        .pos1 = chordis_trace_encode_pos(pos1),
        .pos2 = chordis_trace_encode_pos(pos2),
        .kana1 = chordis_trace_encode_kana(kana1),
        .kana2 = chordis_trace_encode_kana(kana2),
        .result_kana = chordis_trace_encode_kana(result),
        .aux = aux,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_combo_rollover_locked(
    uint8_t outcome, int64_t t1_gap, int64_t t2_overlap,
    uint32_t pos1, uint32_t pos2, uint32_t kana1, uint32_t kana2,
    uint32_t result) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO)) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_ROLLOVER,
        .outcome = outcome,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(t1_gap),
        .val2_ms = chordis_trace_clamp_ms(t2_overlap),
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->combo_sequential_min_overlap_ms),
        .pos1 = chordis_trace_encode_pos(pos1),
        .pos2 = chordis_trace_encode_pos(pos2),
        .kana1 = chordis_trace_encode_kana(kana1),
        .kana2 = chordis_trace_encode_kana(kana2),
        .result_kana = chordis_trace_encode_kana(result),
        .aux = (uint8_t)cfg->combo_sequential_ratio_threshold,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_combo_gap_reject_check_locked(
    const uint32_t incoming[CHORDIS_KANA_SLOTS], uint32_t incoming_pos,
    int64_t incoming_ts) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO) || combo_count == 0) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    struct key_tracker *best = NULL;
    uint32_t best_result = KANA_NONE;
    uint8_t best_outcome = CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP;

    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *cand = &sm.chars[i];
        if (!tracker_is_kana_active(cand) || !cand->combo_eligible) {
            continue;
        }
        bool over_timeout = incoming_ts >= cand->combo_deadline;
        bool over_gap = !combo_gap_within_limit(cand->pressed_ts, incoming_ts);
        if (!over_timeout && !over_gap) {
            continue;
        }
        uint32_t res = lookup_any_combo(cand->kana, incoming);
        if (res == KANA_NONE) {
            continue;
        }
        if (best == NULL || tracker_precedes(best, cand)) {
            best = cand;
            best_result = res;
            best_outcome = over_gap ? CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP
                                    : CHORDIS_TRACE_GAP_EXCEEDED_TIMEOUT;
        }
    }
    if (best == NULL) {
        return;
    }
    uint32_t limit = (best_outcome == CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP &&
                      cfg->combo_max_gap_ms > 0)
                         ? cfg->combo_max_gap_ms
                         : cfg->combo_timeout_ms;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_GAP_REJECT,
        .outcome = best_outcome,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(incoming_ts - best->pressed_ts),
        .val2_ms = CHORDIS_TRACE_MS_NA,
        .limit_ms = chordis_trace_clamp_ms((int64_t)limit),
        .pos1 = chordis_trace_encode_pos(best->position),
        .pos2 = chordis_trace_encode_pos(incoming_pos),
        .kana1 = chordis_trace_encode_kana(best->kana[0]),
        .kana2 = chordis_trace_encode_kana(incoming[0]),
        .result_kana = chordis_trace_encode_kana(best_result),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_shifted_combo_gap_reject_locked(
    const struct key_tracker *t1, const uint32_t incoming[CHORDIS_KANA_SLOTS],
    uint32_t incoming_pos, enum chordis_thumb_side bside, int64_t incoming_ts) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO) ||
        combo_count == 0 || t1 == NULL) {
        return;
    }
    if (combo_gap_within_limit(t1->pressed_ts, incoming_ts)) {
        return;
    }
    uint32_t res = lookup_shifted_combo(t1->kana, incoming, bside);
    if (res == KANA_NONE) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_GAP_REJECT,
        .outcome = CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP | CHORDIS_TRACE_FLAG_BIT0,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(incoming_ts - t1->pressed_ts),
        .val2_ms = CHORDIS_TRACE_MS_NA,
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->combo_max_gap_ms),
        .pos1 = chordis_trace_encode_pos(t1->position),
        .pos2 = chordis_trace_encode_pos(incoming_pos),
        .kana1 = chordis_trace_encode_kana(t1->kana[0]),
        .kana2 = chordis_trace_encode_kana(incoming[0]),
        .result_kana = chordis_trace_encode_kana(res),
        .aux = chordis_trace_encode_shift(bside),
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_combo_3key_cmp_locked(
    uint8_t outcome, int64_t d1, int64_t d2,
    const struct key_tracker *t1, const struct key_tracker *t2,
    uint32_t winner_result) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO)) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    uint32_t limit = (cfg->combo_max_gap_ms > 0) ? cfg->combo_max_gap_ms
                                                 : cfg->combo_timeout_ms;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_3KEY_CMP,
        .outcome = outcome,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(d1),
        .val2_ms = chordis_trace_clamp_ms(d2),
        .limit_ms = chordis_trace_clamp_ms((int64_t)limit),
        .pos1 = chordis_trace_encode_pos(t1->position),
        .pos2 = chordis_trace_encode_pos(t2->position),
        .kana1 = chordis_trace_encode_kana(t1->kana[0]),
        .kana2 = chordis_trace_encode_kana(t2->kana[0]),
        .result_kana = chordis_trace_encode_kana(winner_result),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_combo_timeout_locked(
    const struct key_tracker *t, int64_t now) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_COMBO) || t == NULL) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_COMBO,
        .kind = CHORDIS_TRACE_KIND_COMBO_TIMEOUT,
        .outcome = char_position_held(t->position)
                       ? CHORDIS_TRACE_TIMEOUT_STILL_HELD
                       : CHORDIS_TRACE_TIMEOUT_RELEASED,
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(now - t->pressed_ts),
        .val2_ms = CHORDIS_TRACE_MS_NA,
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->combo_timeout_ms),
        .pos1 = chordis_trace_encode_pos(t->position),
        .pos2 = CHORDIS_TRACE_POS_NA,
        .kana1 = chordis_trace_encode_kana(t->kana[0]),
        .kana2 = CHORDIS_TRACE_KANA_NONE,
        .result_kana = chordis_trace_encode_kana(t->kana[0]),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_thumb_postfix_locked(
    uint8_t outcome, int64_t gap_ms, const struct key_tracker *t,
    uint32_t thumb_pos, enum chordis_thumb_side side) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_THUMB) || t == NULL) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    uint8_t flags = is_oneshot_thumb_mode() ? CHORDIS_TRACE_FLAG_BIT1 : 0u;
    uint32_t shifted = ((size_t)side + 1u < CHORDIS_KANA_SLOTS)
                           ? t->kana[(size_t)side + 1u]
                           : KANA_NONE;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_THUMB,
        .kind = CHORDIS_TRACE_KIND_THUMB_POSTFIX,
        .outcome = (uint8_t)((outcome & CHORDIS_TRACE_OUTCOME_MASK) | flags),
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(gap_ms),
        .val2_ms = CHORDIS_TRACE_MS_NA,
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->timeout_ms),
        .pos1 = chordis_trace_encode_pos(t->position),
        .pos2 = chordis_trace_encode_pos(thumb_pos),
        .kana1 = chordis_trace_encode_kana(t->kana[0]),
        .kana2 = chordis_trace_encode_shift(side),
        .result_kana = chordis_trace_encode_kana(shifted),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_thumb_seq_check_locked(
    uint8_t outcome, bool is_prefix_oneshot, int64_t t1_ms, int64_t t2_ms,
    const struct key_tracker *t, uint32_t thumb_pos,
    enum chordis_thumb_side side) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_THUMB) || t == NULL) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    uint8_t flags = (is_prefix_oneshot ? CHORDIS_TRACE_FLAG_BIT0 : 0u) |
                    (is_oneshot_thumb_mode() ? CHORDIS_TRACE_FLAG_BIT1 : 0u);
    uint32_t shifted = ((size_t)side + 1u < CHORDIS_KANA_SLOTS)
                           ? t->kana[(size_t)side + 1u]
                           : KANA_NONE;
    uint32_t res = (outcome == CHORDIS_TRACE_SEQ_SIMULTANEOUS ||
                    outcome == CHORDIS_TRACE_SEQ_SLOW_PREFIX)
                       ? shifted
                       : t->kana[0];
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_THUMB,
        .kind = CHORDIS_TRACE_KIND_THUMB_SEQ_CHECK,
        .outcome = (uint8_t)((outcome & CHORDIS_TRACE_OUTCOME_MASK) | flags),
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(t1_ms),
        .val2_ms = chordis_trace_clamp_ms(t2_ms),
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->sequential_min_overlap_ms),
        .pos1 = chordis_trace_encode_pos(t->position),
        .pos2 = chordis_trace_encode_pos(thumb_pos),
        .kana1 = chordis_trace_encode_kana(t->kana[0]),
        .kana2 = chordis_trace_encode_shift(side),
        .result_kana = chordis_trace_encode_kana(res),
        .aux = (uint8_t)cfg->sequential_ratio_threshold,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_thumb_3key_cmp_locked(
    uint8_t outcome, bool is_process_b, int64_t v1_ms, int64_t v2_ms,
    const struct key_tracker *t, uint32_t thumb_pos,
    enum chordis_thumb_side side) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_THUMB) || t == NULL) {
        return;
    }
    const struct chordis_timing_config *cfg = active_timing_locked();
    uint8_t flags = (is_process_b ? CHORDIS_TRACE_FLAG_BIT0 : 0u) |
                    (is_oneshot_thumb_mode() ? CHORDIS_TRACE_FLAG_BIT1 : 0u);
    uint32_t shifted = ((size_t)side + 1u < CHORDIS_KANA_SLOTS)
                           ? t->kana[(size_t)side + 1u]
                           : KANA_NONE;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_THUMB,
        .kind = CHORDIS_TRACE_KIND_THUMB_3KEY_CMP,
        .outcome = (uint8_t)((outcome & CHORDIS_TRACE_OUTCOME_MASK) | flags),
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(v1_ms),
        .val2_ms = chordis_trace_clamp_ms(v2_ms),
        .limit_ms = chordis_trace_clamp_ms((int64_t)cfg->timeout_ms),
        .pos1 = chordis_trace_encode_pos(t->position),
        .pos2 = chordis_trace_encode_pos(thumb_pos),
        .kana1 = chordis_trace_encode_kana(t->kana[0]),
        .kana2 = chordis_trace_encode_shift(side),
        .result_kana = chordis_trace_encode_kana(shifted),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

static __attribute__((noinline)) void trace_ht_resolve_locked(
    uint8_t outcome, const struct key_tracker *ht, int64_t val1_ms,
    int64_t val2_ms, uint32_t limit_ms, int32_t partner_pos) {
    if (!chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_HT) || ht == NULL) {
        return;
    }
    uint8_t flags = 0u;
    if (ht->ht_flavor == CHORDIS_HT_FLAVOR_TAP_PREFERRED) {
        flags |= CHORDIS_TRACE_FLAG_BIT0;
    }
    if (ht->partner_is_combo_ambiguous) {
        flags |= CHORDIS_TRACE_FLAG_BIT1;
    }
    if (ht->passthrough_tap) {
        flags |= CHORDIS_TRACE_FLAG_BIT2;
    }
    bool is_hold = (outcome & CHORDIS_TRACE_OUTCOME_MASK) >= 8u;
    struct chordis_trace_record rec = {
        .category = CHORDIS_SYNC_TRACE_CAT_HT,
        .kind = CHORDIS_TRACE_KIND_HT_RESOLVE,
        .outcome = (uint8_t)((outcome & CHORDIS_TRACE_OUTCOME_MASK) | flags),
        .layer = trace_layer_u8(),
        .val1_ms = chordis_trace_clamp_ms(val1_ms),
        .val2_ms = (val2_ms < 0) ? CHORDIS_TRACE_MS_NA
                                 : chordis_trace_clamp_ms(val2_ms),
        .limit_ms = chordis_trace_clamp_ms((int64_t)limit_ms),
        .pos1 = chordis_trace_encode_pos(ht->position),
        .pos2 = (partner_pos >= 0 && partner_pos < 255)
                    ? (uint8_t)partner_pos
                    : CHORDIS_TRACE_POS_NA,
        .kana1 = chordis_trace_encode_kana(ht->kana[0]),
        .kana2 = CHORDIS_TRACE_KANA_NONE,
        .result_kana = is_hold ? CHORDIS_TRACE_KANA_BINDING
                               : chordis_trace_encode_kana(ht->kana[0]),
        .aux = 0u,
    };
    chordis_trace_emit(&rec);
}

/* ── Forward declarations ─────────────────────────────────── */

static void output_kana(uint32_t kana_code, int64_t timestamp);
static void output_combo_result(uint32_t result, uint32_t position,
                                int64_t pressed_ts, int64_t invoke_ts);
static void output_shifted_kana(const uint32_t kana[CHORDIS_KANA_SLOTS],
                                enum chordis_thumb_side side,
                                int64_t timestamp);
static void output_thumb_tap_for(const struct zmk_behavior_binding *tap,
                                 struct zmk_behavior_binding_event press_ev,
                                 uint32_t position, int64_t pressed_ts,
                                 int64_t timestamp);
static void output_thumb_tap_slot(int slot, int64_t timestamp);
static int chordis_engine_flush_locked(int64_t timestamp);
static void start_char_timeout(void);
static void start_deadline_timeout(int64_t deadline);
static void cancel_timeout(void);
static void timeout_handler_locked(struct k_work *work);
static void timeout_handler(struct k_work *work) {
    ENGINE_LOCK();
    timeout_handler_locked(work);
    engine_unlock_and_dispatch();
}
static void start_watchdog(void);
static void cancel_watchdog(void);
static void watchdog_handler_locked(struct k_work *work);
static void ht_combo_grace_handler_locked(struct key_tracker *ht);
static void transition_after_char_resolution_locked(void);
static bool is_hold_active_locked(void);
static void chordis_on_char_released_locked(
    struct zmk_behavior_binding_event event);
static void chordis_on_thumb_released_locked(
    enum chordis_thumb_side side,
    struct zmk_behavior_binding_event event);
static void watchdog_handler(struct k_work *work) {
    ENGINE_LOCK();
    watchdog_handler_locked(work);
    engine_unlock_and_dispatch();
}

static bool defer_release_event(
    enum deferred_release_type type,
    enum chordis_thumb_side thumb_side,
    struct zmk_behavior_binding_event event) {
    int free_slot = -1;

    for (int i = 0; i < CHORDIS_MAX_TRACKERS * 2; i++) {
        struct deferred_release_event *deferred =
            &sm.deferred_releases[i];
        if (deferred->in_use && deferred->type == type &&
            deferred->event.position == event.position) {
            LOG_WRN("duplicate deferred release ignored: type=%d pos=%u",
                    type, event.position);
            return true;
        }
        if (!deferred->in_use && free_slot < 0) {
            free_slot = i;
        }
    }

    if (free_slot < 0) {
        LOG_ERR("deferred release table full: type=%d pos=%u",
                type, event.position);
        return false;
    }

    sm.deferred_releases[free_slot] = (struct deferred_release_event) {
        .in_use = true,
        .type = type,
        .thumb_side = thumb_side,
        .event = event,
    };
    return true;
}

static void defer_tracked_release_event(
    enum deferred_release_type type,
    enum chordis_thumb_side thumb_side,
    struct zmk_behavior_binding_event event) {
    bool tracked =
        type == DEFERRED_CHAR_RELEASE
            ? char_position_held(event.position)
            : thumb_position_held(event.position);

    /* Presses arriving after a generic release failure are suppressed before
     * physical tracking. Their later OFF events must be consumed here rather
     * than occupying capacity reserved for releases of accepted presses. */
    if (!tracked) {
        LOG_DBG("untracked release ignored during binding retry: type=%d pos=%u",
                type, event.position);
        return;
    }

    if (!defer_release_event(type, thumb_side, event)) {
        /* Filtering above makes exhaustion unreachable under the table-size
         * invariant. Preserve a safe recovery path if that invariant is ever
         * violated instead of silently losing a physical OFF. */
        sm.deferred_release_recovery_needed = true;
    }
}

static void recover_deferred_release_overflow_locked(int64_t timestamp) {
    if (!sm.deferred_release_recovery_needed ||
        chordis_binding_release_pending()) {
        return;
    }

    sm.deferred_release_recovery_needed = false;
    if (chordis_engine_flush_locked(timestamp) < 0) {
        sm.deferred_release_recovery_needed = true;
    }
}

static int deferred_release_first(void) {
    int first = -1;

    for (int i = 0; i < CHORDIS_MAX_TRACKERS * 2; i++) {
        struct deferred_release_event *candidate =
            &sm.deferred_releases[i];
        if (!candidate->in_use) {
            continue;
        }
        if (first < 0 ||
            candidate->event.timestamp <
                sm.deferred_releases[first].event.timestamp ||
            (candidate->event.timestamp ==
                 sm.deferred_releases[first].event.timestamp &&
             candidate->event.position <
                 sm.deferred_releases[first].event.position)) {
            first = i;
        }
    }
    return first;
}

static uint32_t delay_until_deadline(int64_t deadline) {
    int64_t remaining = deadline - k_uptime_get();
    if (remaining <= 0) {
        return 0;
    }
    if (remaining > UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)remaining;
}

/* Work-queue latency must not extend an input acceptance window. Resolve an
 * already-due deadline before interpreting a later event, even if Zephyr has
 * not yet dispatched the corresponding delayable-work callback. */
static void process_expired_deadlines_before_event(int64_t event_timestamp) {
    int64_t now = k_uptime_get();
    uint32_t processed_ht_grace = 0;
    uint32_t processed_hold_commit = 0;
    uint32_t processed_tapping_term = 0;
    int64_t processed_timeout_deadline = -1;
    int64_t processed_watchdog_deadline = -1;

    enum due_deadline_kind {
        DUE_NONE,
        DUE_HT_COMBO_GRACE,
        DUE_HOLD_COMMIT,
        DUE_TAPPING_TERM,
        DUE_TIMEOUT,
        DUE_WATCHDOG,
    };

    if (chordis_binding_release_pending()) {
        return;
    }

    for (;;) {
        enum due_deadline_kind kind = DUE_NONE;
        int index = -1;
        int64_t deadline = INT64_MAX;

        /* Undecided HT combo/thumb conflict grace deadline (spec §5.9.6). */
        if (undecided_ht != NULL && undecided_ht->in_use &&
            undecided_ht->waiting_combo_grace &&
            undecided_ht->combo_grace_deadline > 0 &&
            undecided_ht->combo_grace_deadline <= event_timestamp &&
            undecided_ht->combo_grace_deadline <= now) {
            int ht_idx = (int)(undecided_ht - sm.chars);
            if (ht_idx >= 0 && ht_idx < CHORDIS_MAX_TRACKERS &&
                (processed_ht_grace & (UINT32_C(1) << ht_idx)) == 0) {
                kind = DUE_HT_COMBO_GRACE;
                index = ht_idx;
                deadline = undecided_ht->combo_grace_deadline;
            }
        }

        /* At an equal deadline, a partner-release hold decision must run
         * before tapping-term and combo timeout. The deadline itself marks
         * the end of the tap grace, so resolving the combo first would extend
         * that grace by callback ordering. */
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *t = &sm.chars[i];
            int64_t candidate = t->hold_commit_deadline;
            if ((processed_hold_commit & (UINT32_C(1) << i)) ||
                !t->in_use || !t->awaiting_hold_commit ||
                candidate <= 0 || candidate > event_timestamp ||
                candidate > now) {
                continue;
            }
            if (candidate < deadline ||
                (candidate == deadline && kind == DUE_HOLD_COMMIT &&
                 tracker_precedes(t, &sm.chars[index]))) {
                kind = DUE_HOLD_COMMIT;
                index = i;
                deadline = candidate;
            }
        }

        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *t = &sm.chars[i];
            int64_t candidate = t->tapping_term_deadline;
            if ((processed_tapping_term & (UINT32_C(1) << i)) ||
                !t->in_use || !t->has_hold ||
                t->resolution != TRK_UNDECIDED ||
                candidate <= 0 || candidate > event_timestamp ||
                candidate > now) {
                continue;
            }
            if (candidate < deadline ||
                (candidate == deadline && kind == DUE_TAPPING_TERM &&
                 tracker_precedes(t, &sm.chars[index]))) {
                kind = DUE_TAPPING_TERM;
                index = i;
                deadline = candidate;
            }
        }

        if (sm.timeout_deadline > 0 &&
            sm.timeout_deadline != processed_timeout_deadline &&
            sm.timeout_deadline <= event_timestamp &&
            sm.timeout_deadline <= now &&
            sm.timeout_deadline < deadline) {
            kind = DUE_TIMEOUT;
            index = -1;
            deadline = sm.timeout_deadline;
        }
        if (sm.watchdog_deadline > 0 &&
            sm.watchdog_deadline != processed_watchdog_deadline &&
            sm.watchdog_deadline <= event_timestamp &&
            sm.watchdog_deadline <= now &&
            sm.watchdog_deadline < deadline) {
            kind = DUE_WATCHDOG;
            index = -1;
            deadline = sm.watchdog_deadline;
        }

        switch (kind) {
        case DUE_HT_COMBO_GRACE:
            processed_ht_grace |= UINT32_C(1) << index;
            k_work_cancel_delayable(&sm.chars[index].hold_commit_timer);
            ht_combo_grace_handler_locked(&sm.chars[index]);
            break;
        case DUE_HOLD_COMMIT:
            processed_hold_commit |= UINT32_C(1) << index;
            k_work_cancel_delayable(
                &sm.chars[index].hold_commit_timer);
            hold_commit_handler_locked(
                (struct k_work *)&sm.chars[index].hold_commit_timer);
            break;
        case DUE_TAPPING_TERM:
            processed_tapping_term |= UINT32_C(1) << index;
            k_work_cancel_delayable(
                &sm.chars[index].tapping_term_timer);
            tapping_term_handler_locked(
                (struct k_work *)&sm.chars[index].tapping_term_timer);
            break;
        case DUE_TIMEOUT:
            processed_timeout_deadline = deadline;
            k_work_cancel_delayable(&sm.timeout_work);
            timeout_handler_locked((struct k_work *)&sm.timeout_work);
            break;
        case DUE_WATCHDOG:
            processed_watchdog_deadline = deadline;
            k_work_cancel_delayable(&sm.watchdog_work);
            watchdog_handler_locked((struct k_work *)&sm.watchdog_work);
            break;
        case DUE_NONE:
            return;
        }

        drain_actions_while_locked();

        if (chordis_binding_release_pending()) {
            return;
        }
    }
}

/* ── Initialisation ───────────────────────────────────────── */

static void chordis_engine_init_locked(void) {
    if (sm.timer_initialized) {
        return;
    }

    /* Read global timing defaults from DT if the config node exists */
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_config)
    global_timing.timeout_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), timeout_ms);
    global_timing.combo_timeout_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), combo_timeout_ms);
    global_timing.combo_max_gap_ms =
        DT_PROP_OR(DT_INST(0, zmk_chord_input_config), combo_max_gap_ms, 0);
    global_timing.combo_sequential_ratio_threshold =
        DT_PROP_OR(DT_INST(0, zmk_chord_input_config),
                   combo_sequential_ratio_threshold, 1);
    global_timing.combo_sequential_min_overlap_ms =
        DT_PROP_OR(DT_INST(0, zmk_chord_input_config),
                   combo_sequential_min_overlap_ms, 20);
    global_timing.sequential_ratio_threshold =
        DT_PROP(DT_INST(0, zmk_chord_input_config), sequential_ratio_threshold);
    global_timing.sequential_min_overlap_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), sequential_min_overlap_ms);
    global_timing.thumb_shift_mode = COND_CODE_1(
        DT_NODE_HAS_PROP(DT_INST(0, zmk_chord_input_config), thumb_shift_mode),
        ((enum chordis_thumb_shift_mode)DT_ENUM_IDX(
            DT_INST(0, zmk_chord_input_config), thumb_shift_mode)),
        (CHORDIS_THUMB_SHIFT_CONTINUOUS));
    global_timing.thumb_watchdog_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), thumb_watchdog_ms);
    global_timing.default_combo_match_mode = COND_CODE_1(
        DT_NODE_HAS_PROP(DT_INST(0, zmk_chord_input_config), default_combo_match_mode),
        ((enum chordis_combo_match_mode)(
            DT_ENUM_IDX(DT_INST(0, zmk_chord_input_config), default_combo_match_mode) + 1)),
        (CHORDIS_COMBO_MATCH_ANY_FACE));
    global_timing.combo_commit_mode = COND_CODE_1(
        DT_NODE_HAS_PROP(DT_INST(0, zmk_chord_input_config), combo_commit_mode),
        ((enum chordis_combo_commit_mode)DT_ENUM_IDX(
            DT_INST(0, zmk_chord_input_config), combo_commit_mode)),
        (CHORDIS_COMBO_COMMIT_ON_RELEASE));
    global_timing.default_ht_flavor = COND_CODE_1(
        DT_NODE_HAS_PROP(DT_INST(0, zmk_chord_input_config), default_hold_tap_flavor),
        ((enum chordis_ht_flavor)(
            DT_ENUM_IDX(DT_INST(0, zmk_chord_input_config), default_hold_tap_flavor) + 1)),
        (CHORDIS_HT_FLAVOR_BALANCED));
    global_timing.default_hold_trigger_on_release =
        DT_PROP_OR(DT_INST(0, zmk_chord_input_config), default_hold_trigger_on_release, false);
    global_timing.default_tapping_term_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), default_tapping_term_ms);
    global_timing.default_quick_tap_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), default_quick_tap_ms);
    global_timing.default_require_prior_idle_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), default_require_prior_idle_ms);
    global_timing.hold_after_partner_release_ms =
        DT_PROP(DT_INST(0, zmk_chord_input_config), hold_after_partner_release_ms);
    auto_off_ime_keycode_explicit =
        DT_NODE_HAS_PROP(DT_INST(0, zmk_chord_input_config), auto_off_ime_keycode);
    auto_off_ime_keycode =
        DT_PROP_OR(DT_INST(0, zmk_chord_input_config), auto_off_ime_keycode, LANG2);
    invalidate_combo_index_locked();
#endif

    k_work_init_delayable(&sm.timeout_work, timeout_handler);
    k_work_init_delayable(&sm.watchdog_work, watchdog_handler);
    sm.state = CHORDIS_IDLE;
    sm.thumb_position = CHORDIS_NO_POSITION;
    sm.buffered_thumb_position = CHORDIS_NO_POSITION;
    sm.timer_initialized = true;

    LOG_DBG("chordis engine init: timeout=%d combo_timeout=%d ratio=%d "
            "min_overlap=%d thumb_watchdog=%d default_tt=%d default_qt=%d "
            "hold_after_partner_release=%d",
            global_timing.timeout_ms, global_timing.combo_timeout_ms,
            global_timing.sequential_ratio_threshold, global_timing.sequential_min_overlap_ms,
            global_timing.thumb_watchdog_ms,
            global_timing.default_tapping_term_ms,
            global_timing.default_quick_tap_ms,
            global_timing.hold_after_partner_release_ms);
}

void chordis_engine_init(void) {
    ENGINE_LOCK();
    chordis_engine_init_locked();
    ENGINE_UNLOCK();
}

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)
static int chordis_engine_sys_init(void) {
    chordis_engine_init();
    return 0;
}

SYS_INIT(chordis_engine_sys_init, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
#endif

#ifdef CHORDIS_HOST_TEST
static void ensure_dyn_layout_storage_locked(void) {
    if (layout_table != NULL && layout_table != test_layouts && layout_count > 0) {
        memcpy(test_layouts, layout_table, layout_count * sizeof(test_layouts[0]));
        layout_table = test_layouts;
    }
}
#endif

void chordis_engine_set_globals(uint32_t default_tapping_term_ms,
                                uint32_t default_quick_tap_ms,
                                uint32_t hold_after_partner_release_ms) {
    ENGINE_LOCK();
    if (default_tapping_term_ms != CHORDIS_KEEP) {
        global_timing.default_tapping_term_ms = default_tapping_term_ms;
    }
    if (default_quick_tap_ms != CHORDIS_KEEP) {
        global_timing.default_quick_tap_ms = default_quick_tap_ms;
    }
    if (hold_after_partner_release_ms != CHORDIS_KEEP) {
        global_timing.hold_after_partner_release_ms = hold_after_partner_release_ms;
    }
#ifdef CHORDIS_HOST_TEST
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            if (default_tapping_term_ms != CHORDIS_KEEP) {
                test_layouts[i].timing.default_tapping_term_ms = default_tapping_term_ms;
            }
            if (default_quick_tap_ms != CHORDIS_KEEP) {
                test_layouts[i].timing.default_quick_tap_ms = default_quick_tap_ms;
            }
            if (hold_after_partner_release_ms != CHORDIS_KEEP) {
                test_layouts[i].timing.hold_after_partner_release_ms = hold_after_partner_release_ms;
            }
        }
    }
#endif
    ENGINE_UNLOCK();
}

void chordis_engine_set_require_prior_idle_global(uint32_t default_require_prior_idle_ms) {
    ENGINE_LOCK();
    if (default_require_prior_idle_ms != CHORDIS_KEEP) {
        global_timing.default_require_prior_idle_ms = default_require_prior_idle_ms;
#ifdef CHORDIS_HOST_TEST
        if (layout_table != NULL && layout_count > 0) {
            ensure_dyn_layout_storage_locked();
            for (size_t i = 0; i < layout_count; i++) {
                test_layouts[i].timing.default_require_prior_idle_ms =
                    default_require_prior_idle_ms;
            }
        }
#endif
    }
    ENGINE_UNLOCK();
}

void chordis_engine_set_ht_defaults(enum chordis_ht_flavor default_flavor,
                                    bool default_hold_trigger_on_release) {
    ENGINE_LOCK();
    if (default_flavor == CHORDIS_HT_FLAVOR_BALANCED ||
        default_flavor == CHORDIS_HT_FLAVOR_TAP_PREFERRED) {
        global_timing.default_ht_flavor = default_flavor;
    }
    global_timing.default_hold_trigger_on_release = default_hold_trigger_on_release;
#ifdef CHORDIS_HOST_TEST
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            if (default_flavor == CHORDIS_HT_FLAVOR_BALANCED ||
                default_flavor == CHORDIS_HT_FLAVOR_TAP_PREFERRED) {
                test_layouts[i].timing.default_ht_flavor = default_flavor;
            }
            test_layouts[i].timing.default_hold_trigger_on_release =
                default_hold_trigger_on_release;
        }
    }
#endif
    ENGINE_UNLOCK();
}

/* ── Hold-tap decision & capture/replay helpers ───────────── */

static bool position_in_list(const int32_t *positions, uint32_t count, int32_t pos) {
    if (positions == NULL || count == 0 || pos < 0) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (positions[i] == pos) {
            return true;
        }
    }
    return false;
}

/* ZMK-standard positional hold-tap (behavior_hold_tap.c L517-572). */
static enum ht_decision_status
decide_positional_hold_locked(const struct key_tracker *ht,
                              enum ht_decision_status status) {
    if (ht->hold_trigger_positions_count == 0) {
        return status;
    }
    if (ht->first_other_pressed_pos == -1) {
        return status;
    }
    if (position_in_list(ht->hold_trigger_positions,
                         ht->hold_trigger_positions_count,
                         ht->first_other_pressed_pos)) {
        return status;
    }
    if (!ht->hold_trigger_on_release) {
        return HT_STATUS_TAP;
    }
    if (ht->first_other_released_pos == -1) {
        if (status == HT_STATUS_HOLD_INTERRUPT) {
            return HT_STATUS_UNDECIDED;
        }
        return status;
    }
    if (position_in_list(ht->hold_trigger_positions,
                         ht->hold_trigger_positions_count,
                         ht->first_other_released_pos)) {
        return status;
    }
    return HT_STATUS_TAP;
}

static enum ht_decision_status decide_ht_locked(struct key_tracker *ht,
                                                enum ht_decision_moment moment,
                                                int64_t ev_ts) {
    enum ht_decision_status status = HT_STATUS_UNDECIDED;

    /* Step 2: flavor */
    switch (ht->ht_flavor) {
    case CHORDIS_HT_FLAVOR_BALANCED:
        if (moment == HT_OTHER_KEY_UP || moment == HT_COMBO_GRACE_TIMER_EVENT) {
            status = HT_STATUS_HOLD_INTERRUPT;
        } else if (moment == HT_TIMER_EVENT) {
            status = HT_STATUS_HOLD_TIMER;
        }
        break;
    case CHORDIS_HT_FLAVOR_TAP_PREFERRED:
    default:
        if (moment == HT_TIMER_EVENT || moment == HT_COMBO_GRACE_TIMER_EVENT) {
            status = HT_STATUS_HOLD_TIMER;
        }
        break;
    }

    if (status == HT_STATUS_UNDECIDED) {
        /* Under tap-preferred, a combo/thumb conflict partner release near
         * tapping-term-ms extends the deadline to max(tt, partner_up + grace). */
        if (moment == HT_OTHER_KEY_UP &&
            ht->ht_flavor == CHORDIS_HT_FLAVOR_TAP_PREFERRED &&
            ht->partner_is_combo_ambiguous &&
            ht->hold_after_partner_release_ms > 1) {
            int64_t grace_deadline =
                ev_ts + (int64_t)ht->hold_after_partner_release_ms;
            if (grace_deadline > ht->tapping_term_deadline) {
                ht->waiting_combo_grace = true;
                ht->combo_grace_deadline = grace_deadline;
                k_work_reschedule(&ht->hold_commit_timer,
                                  K_MSEC(delay_until_deadline(grace_deadline)));
            }
        }
        return HT_STATUS_UNDECIDED;
    }

    /* Step 3: positional hold-tap */
    status = decide_positional_hold_locked(ht, status);
    if (status == HT_STATUS_UNDECIDED) {
        return HT_STATUS_UNDECIDED;
    }

    /* Step 4: Chordis combo/thumb conflict grace for balanced interrupt hold */
    if (moment == HT_OTHER_KEY_UP &&
        status == HT_STATUS_HOLD_INTERRUPT &&
        ht->partner_is_combo_ambiguous &&
        !ht->waiting_combo_grace &&
        ht->hold_after_partner_release_ms > 1) {
        int64_t grace_deadline =
            ev_ts + (int64_t)ht->hold_after_partner_release_ms;
        ht->waiting_combo_grace = true;
        ht->combo_grace_deadline = grace_deadline;
        k_work_reschedule(&ht->hold_commit_timer,
                          K_MSEC(delay_until_deadline(grace_deadline)));
        return HT_STATUS_UNDECIDED;
    }

    return status;
}

static void resolve_undecided_ht_as_tap_locked(struct key_tracker *ht,
                                               bool from_ht_key_up,
                                               int64_t ev_ts) {
    if (ht == NULL || !ht->in_use || ht->resolution == TRK_HOLD) {
        return;
    }

    bool is_pt_tap = ht->passthrough_tap;
    tracker_resolve_as_tap(ht);
#if CHORDIS_HAS_POSITION_LISTENER
    ht_captured_char_count = 0;
#endif

    if (is_pt_tap) {
        uint32_t saved_pos = ht->position;
        int64_t saved_ts = ht->pressed_ts;
        zmk_keymap_layer_id_t default_layer = zmk_keymap_layer_default();
        const struct zmk_behavior_binding *base =
            zmk_keymap_get_layer_binding_at_idx(default_layer, (uint8_t)saved_pos);
        if (base != NULL && base->behavior_dev != NULL) {
            struct zmk_behavior_binding base_copy = *base;
            struct zmk_behavior_binding_event base_ev =
                tracker_event_at(ht, from_ht_key_up ? ev_ts : saved_ts);
            base_ev.layer = default_layer;
            ht->pt_tap_binding = base_copy;
            ht->pt_tap_layer = (uint8_t)default_layer;
            ht->pt_tap_active = true;

            drain_actions_while_locked();
            ENGINE_UNLOCK();
            int ret = zmk_behavior_invoke_binding(&base_copy, base_ev, true);
            ENGINE_LOCK();

            if (!ht->in_use || ht->position != saved_pos || ht->pressed_ts != saved_ts) {
                if (ret >= 0) {
                    ENGINE_UNLOCK();
                    (void)chordis_binding_release_or_defer(&base_copy, base_ev);
                    ENGINE_LOCK();
                }
                return;
            }
            if (ret < 0) {
                LOG_ERR("passthrough-tap press failed: pos=%u err=%d", saved_pos, ret);
                ht->pt_tap_active = false;
                tracker_free(ht);
            }
        } else {
            tracker_free(ht);
        }
        return;
    }

    if (sm.state == CHORDIS_CHAR_WAIT) {
        start_char_timeout();
    }
}

static bool resolve_undecided_ht_as_hold_locked(struct key_tracker *ht,
                                                int64_t hold_ts,
                                                enum ht_hold_source source) {
    if (ht == NULL || !ht->in_use || !ht->has_hold ||
        ht->resolution != TRK_UNDECIDED) {
        return false;
    }

    uint32_t saved_pos = ht->position;
    int64_t saved_ts = ht->pressed_ts;
    bool is_pt_tap = ht->passthrough_tap;
    struct zmk_behavior_binding binding = ht->hold_binding;
    struct zmk_behavior_binding_event ev = tracker_event_at(ht, hold_ts);

    if (ht->tapping_term_timer_inited) {
        k_work_cancel_delayable(&ht->tapping_term_timer);
    }
    if (ht->hold_commit_timer_inited) {
        k_work_cancel_delayable(&ht->hold_commit_timer);
    }
    ht->waiting_combo_grace = false;
    ht->combo_grace_deadline = 0;

    if (!is_pt_tap) {
        flush_trackers_before_as_kana(ht);
    }
    drain_actions_while_locked();

    if (!ht->in_use || ht->position != saved_pos || ht->pressed_ts != saved_ts ||
        !ht->has_hold || ht->resolution != TRK_UNDECIDED ||
        !char_position_held(ht->position)) {
        if (undecided_ht == ht) {
            undecided_ht = NULL;
#if CHORDIS_HAS_POSITION_LISTENER
            ht_captured_char_count = 0;
#endif
        }
        return false;
    }

    ENGINE_UNLOCK();
    int ret = zmk_behavior_invoke_binding(&binding, ev, true);
    ENGINE_LOCK();

    if (!ht->in_use || ht->position != saved_pos || ht->pressed_ts != saved_ts ||
        !ht->has_hold || ht->resolution != TRK_UNDECIDED) {
        if (ret >= 0) {
            ENGINE_UNLOCK();
            (void)chordis_binding_release_or_defer(&binding, ev);
            ENGINE_LOCK();
        }
        return false;
    }

    if (ret < 0) {
        LOG_ERR("hold press failed: pos=%d err=%d; suppressing hold key",
                ht->position, ret);
        if (undecided_ht == ht) {
            undecided_ht = NULL;
#if CHORDIS_HAS_POSITION_LISTENER
            ht_captured_char_count = 0;
#endif
        }
        tracker_free(ht);
        if (!is_pt_tap) {
            flush_plain_trackers_as_kana();
            transition_after_char_resolution_locked();
        }
        return true;
    }

    LOG_DBG("HT resolved to HOLD: pos=%d source=%d", ht->position, source);
    if (combo_pending_contains(ht)) {
        combo_pending_clear();
    }
    ht->resolution = TRK_HOLD;
    ht->hold_source = source;
    if (undecided_ht == ht) {
        undecided_ht = NULL;
#if CHORDIS_HAS_POSITION_LISTENER
        ht_captured_char_count = 0;
#endif
    }
    if (!is_pt_tap) {
        transition_after_char_resolution_locked();
    }
    return true;
}

static void ht_combo_grace_handler_locked(struct key_tracker *ht) {
    if (ht == NULL || !ht->in_use || !ht->waiting_combo_grace) {
        return;
    }
    if (chordis_binding_release_pending()) {
        k_work_reschedule(&ht->hold_commit_timer, K_MSEC(10));
        return;
    }
    int64_t now = k_uptime_get();
    if (now < ht->combo_grace_deadline) {
        k_work_reschedule(&ht->hold_commit_timer,
                          K_MSEC(ht->combo_grace_deadline - now));
        return;
    }
    int64_t grace_ts = ht->combo_grace_deadline;
    int64_t grace_elapsed = (int64_t)ht->hold_after_partner_release_ms;
    ht->waiting_combo_grace = false;
    ht->combo_grace_deadline = 0;

    if (!char_position_held(ht->position)) {
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_GRACE_RESCUED, ht,
                                grace_ts - ht->pressed_ts, grace_elapsed,
                                ht->hold_after_partner_release_ms,
                                ht->first_other_pressed_pos);
        resolve_undecided_ht_as_tap_locked(ht, false, grace_ts);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        ENGINE_UNLOCK();
        ht_replay_captured_unlocked();
        ENGINE_LOCK();
#endif
        return;
    }

    enum ht_decision_status decision =
        decide_ht_locked(ht, HT_COMBO_GRACE_TIMER_EVENT, grace_ts);
    if (decision == HT_STATUS_HOLD_INTERRUPT || decision == HT_STATUS_HOLD_TIMER) {
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_HOLD_GRACE_EXPIRED, ht,
                                grace_ts - ht->pressed_ts, grace_elapsed,
                                ht->hold_after_partner_release_ms,
                                ht->first_other_pressed_pos);
        enum ht_hold_source src = (decision == HT_STATUS_HOLD_INTERRUPT)
                                      ? HT_HOLD_INTERRUPT
                                      : HT_HOLD_TIMER;
        bool need_replay = resolve_undecided_ht_as_hold_locked(ht, grace_ts, src);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        if (need_replay) {
            ENGINE_UNLOCK();
            ht_replay_captured_unlocked();
            ENGINE_LOCK();
        }
#else
        (void)need_replay;
#endif
    } else if (decision == HT_STATUS_TAP) {
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_POSITIONAL, ht,
                                grace_ts - ht->pressed_ts, grace_elapsed,
                                ht->hold_after_partner_release_ms,
                                ht->first_other_pressed_pos);
        resolve_undecided_ht_as_tap_locked(ht, false, grace_ts);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        ENGINE_UNLOCK();
        ht_replay_captured_unlocked();
        ENGINE_LOCK();
#endif
    }
}

#if CHORDIS_HAS_POSITION_LISTENER
static bool should_passthrough_locked(void) {
    return is_hold_active_locked() ||
           chordis_is_passthrough_behavior_active() ||
           ((zmk_hid_get_explicit_mods() &
             (MOD_LCTL | MOD_RCTL | MOD_LSFT | MOD_RSFT |
              MOD_LALT | MOD_RALT | MOD_LGUI | MOD_RGUI)) != 0);
}

static bool ht_is_partner_combo_ambiguous_locked(
    const struct key_tracker *ht,
    enum chordis_binding_kind partner_kind,
    const uint32_t *partner_kana,
    zmk_keymap_layer_id_t partner_layer,
    int64_t partner_ts) {
    if (ht == NULL || ht->passthrough_tap) {
        return false;
    }
    if (partner_layer > 0 && layout_count > 0 && layout_table != NULL &&
        find_layout_for_layer_locked((int)partner_layer) != active_layout_idx) {
        return false;
    }
    if (partner_kind == CHORDIS_BINDING_CHAR && partner_kana != NULL) {
        if (combo_count == 0 || active_combo_set_mask == 0u || !ht->combo_eligible ||
            partner_ts >= ht->combo_deadline ||
            !combo_gap_within_limit(ht->pressed_ts, partner_ts)) {
            return false;
        }
        return lookup_any_combo(ht->kana, partner_kana) != KANA_NONE ||
               has_potential_chain(ht->kana, partner_kana);
    }
    if (partner_kind == CHORDIS_BINDING_THUMB) {
        int64_t gap = partner_ts - ht->pressed_ts;
        return gap >= 0 && gap < (int64_t)active_timing_locked()->timeout_ms;
    }
    return false;
}

static bool ht_forms_3key_combo_locked(const struct key_tracker *ht,
                                       const uint32_t k1[CHORDIS_KANA_SLOTS],
                                       int64_t k1_ts,
                                       const uint32_t k2[CHORDIS_KANA_SLOTS],
                                       int64_t k2_ts) {
    if (ht == NULL || k1 == NULL || k2 == NULL ||
        combo_count == 0 || active_combo_set_mask == 0u ||
        !ht->combo_eligible || k2_ts >= ht->combo_deadline ||
        !combo_gap_within_limit(k1_ts, k2_ts)) {
        return false;
    }
    if (lookup_direct_triple(ht->kana, k1, k2) != KANA_NONE) {
        return true;
    }
    uint32_t inter12 = lookup_any_combo(ht->kana, k1);
    if (inter12 != KANA_NONE &&
        lookup_chain_stage2_unshifted(inter12, k2) != KANA_NONE) {
        return true;
    }
    uint32_t inter13 = lookup_any_combo(ht->kana, k2);
    if (inter13 != KANA_NONE &&
        lookup_chain_stage2_unshifted(inter13, k1) != KANA_NONE) {
        return true;
    }
    uint32_t inter23 = lookup_any_combo(k1, k2);
    if (inter23 != KANA_NONE &&
        lookup_chain_stage2_unshifted(inter23, ht->kana) != KANA_NONE) {
        return true;
    }
    return false;
}

static int chordis_position_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev == NULL) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    ENGINE_LOCK();
    chordis_engine_init_locked();

    /* [1] binding_release_pending: bubble so behavior adapters suppress/defer */
    if (chordis_binding_release_pending()) {
        ENGINE_UNLOCK();
        return ZMK_EV_EVENT_BUBBLE;
    }

    /* [2] undecided_ht != NULL: first advance expired deadlines */
    if (undecided_ht != NULL) {
        process_expired_deadlines_before_event(ev->timestamp);
        if (chordis_binding_release_pending()) {
            engine_unlock_and_dispatch();
            return ZMK_EV_EVENT_BUBBLE;
        }
    }

    if (undecided_ht != NULL) {
        struct key_tracker *ht = undecided_ht;

        /* (b) HT's own event */
        if (ev->position == ht->position) {
            if (!ev->state) {
                if (ht->waiting_combo_grace) {
                    int64_t partner_rel_ts =
                        ht->combo_grace_deadline -
                        (int64_t)ht->hold_after_partner_release_ms;
                    trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_GRACE_RESCUED, ht,
                                            ev->timestamp - ht->pressed_ts,
                                            ev->timestamp - partner_rel_ts,
                                            ht->hold_after_partner_release_ms,
                                            ht->first_other_pressed_pos);
                } else {
                    trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_OWN_RELEASE, ht,
                                            ev->timestamp - ht->pressed_ts, -1,
                                            ht->tapping_term_ms,
                                            ht->first_other_pressed_pos);
                }
                resolve_undecided_ht_as_tap_locked(ht, true, ev->timestamp);
                engine_unlock_and_dispatch();
                ht_replay_captured_unlocked();
                return ZMK_EV_EVENT_BUBBLE;
            }
            engine_unlock_and_dispatch();
            return ZMK_EV_EVENT_BUBBLE;
        }

        /* (c) Release of a key pressed BEFORE undecided_ht (never captured) */
        if (!ev->state && !ht_have_captured_keydown_locked(ev->position)) {
            engine_unlock_and_dispatch();
            return ZMK_EV_EVENT_BUBBLE;
        }

        /* (d) Capture press of another key or release of a captured key */
        struct zmk_position_state_changed_event copied =
            copy_raised_zmk_position_state_changed(ev);
        if (ht_capture_event_locked(&copied) < 0) {
            /* Spec §14.1: buffer full — force TAP, replay all, bubble incoming */
            LOG_WRN("chordis_ht: capture buffer full; forcing TAP on pos=%u",
                    ht->position);
            trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_FORCE, ht,
                                    ev->timestamp - ht->pressed_ts, -1,
                                    ht->tapping_term_ms,
                                    ht->first_other_pressed_pos);
            resolve_undecided_ht_as_tap_locked(ht, false, ev->timestamp);
            engine_unlock_and_dispatch();
            ht_replay_captured_unlocked();
            return ZMK_EV_EVENT_BUBBLE;
        }

        enum ht_decision_status decision = HT_STATUS_UNDECIDED;
        bool decided_by_3key = false;
        bool decided_by_grace_3rd = false;
        int64_t grace_3rd_elapsed = -1;
        if (ev->state) {
            const uint32_t *partner_kana = NULL;
            zmk_keymap_layer_id_t partner_layer = 0;
            enum chordis_binding_kind partner_kind =
                resolve_effective_binding_kind_locked(ev->position, &partner_kana,
                                                      NULL, &partner_layer);

            if (ht->first_other_pressed_pos == -1) {
                ht->first_other_pressed_pos = (int32_t)ev->position;
                ht->partner_is_combo_ambiguous =
                    ht_is_partner_combo_ambiguous_locked(ht, partner_kind,
                                                         partner_kana, partner_layer,
                                                         ev->timestamp);
            }

            bool partner_same_layout =
                !(partner_layer > 0 && layout_count > 0 && layout_table != NULL &&
                  find_layout_for_layer_locked((int)partner_layer) != active_layout_idx);
            if (partner_kind == CHORDIS_BINDING_CHAR && partner_kana != NULL &&
                partner_same_layout) {
                if (ht_captured_char_count == 1 && !ht->waiting_combo_grace &&
                    !ht->passthrough_tap &&
                    ht_forms_3key_combo_locked(ht, ht_captured_char_kana[0],
                                               ht_captured_char_ts[0],
                                               partner_kana, ev->timestamp)) {
                    decision = HT_STATUS_TAP;
                    decided_by_3key = true;
                }
                if (ht_captured_char_count < ARRAY_SIZE(ht_captured_char_kana)) {
                    ht_captured_char_kana[ht_captured_char_count] = partner_kana;
                    ht_captured_char_ts[ht_captured_char_count] = ev->timestamp;
                    ht_captured_char_count++;
                }
            }

            if (decision == HT_STATUS_UNDECIDED && ht->waiting_combo_grace) {
                bool new_is_combo = ht_is_partner_combo_ambiguous_locked(
                    ht, partner_kind, partner_kana, partner_layer, ev->timestamp);
                if (!new_is_combo) {
                    int64_t partner_rel_ts =
                        ht->combo_grace_deadline -
                        (int64_t)ht->hold_after_partner_release_ms;
                    grace_3rd_elapsed = ev->timestamp - partner_rel_ts;
                    decided_by_grace_3rd = true;
                    ht->waiting_combo_grace = false;
                    ht->combo_grace_deadline = 0;
                    k_work_cancel_delayable(&ht->hold_commit_timer);
                    decision = decide_positional_hold_locked(ht, HT_STATUS_HOLD_INTERRUPT);
                }
            }

            if (decision == HT_STATUS_UNDECIDED) {
                decision = decide_ht_locked(ht, HT_OTHER_KEY_DOWN, ev->timestamp);
            }
        } else {
            if (ht->first_other_released_pos == -1) {
                ht->first_other_released_pos = (int32_t)ev->position;
            }
            decision = decide_ht_locked(ht, HT_OTHER_KEY_UP, ev->timestamp);
        }

        if (decision == HT_STATUS_HOLD_INTERRUPT || decision == HT_STATUS_HOLD_TIMER) {
            uint8_t ht_out = decided_by_grace_3rd
                                 ? CHORDIS_TRACE_HT_HOLD_GRACE_3RD_KEY
                                 : (decision == HT_STATUS_HOLD_INTERRUPT
                                        ? CHORDIS_TRACE_HT_HOLD_INTERRUPT
                                        : CHORDIS_TRACE_HT_HOLD_TIMER);
            uint32_t ht_lim = decided_by_grace_3rd
                                  ? ht->hold_after_partner_release_ms
                                  : ht->tapping_term_ms;
            trace_ht_resolve_locked(ht_out, ht, ev->timestamp - ht->pressed_ts,
                                    grace_3rd_elapsed, ht_lim,
                                    (int32_t)ev->position);
            enum ht_hold_source src = (decision == HT_STATUS_HOLD_INTERRUPT)
                                          ? HT_HOLD_INTERRUPT
                                          : HT_HOLD_TIMER;
            bool need_replay = resolve_undecided_ht_as_hold_locked(ht, ev->timestamp, src);
            engine_unlock_and_dispatch();
            if (need_replay) {
                ht_replay_captured_unlocked();
            }
        } else if (decision == HT_STATUS_TAP) {
            uint8_t ht_out = decided_by_3key
                                 ? CHORDIS_TRACE_HT_TAP_3KEY_COMBO
                                 : CHORDIS_TRACE_HT_TAP_POSITIONAL;
            trace_ht_resolve_locked(ht_out, ht, ev->timestamp - ht->pressed_ts,
                                    grace_3rd_elapsed, ht->tapping_term_ms,
                                    (int32_t)ev->position);
            resolve_undecided_ht_as_tap_locked(ht, false, ev->timestamp);
            engine_unlock_and_dispatch();
            ht_replay_captured_unlocked();
        } else {
            engine_unlock_and_dispatch();
        }
        return ZMK_EV_EVENT_CAPTURED;
    }

    /* [3] undecided_ht == NULL: external key auto-flush (spec §9) */
    if (ev->state && chordis_active_layer > 0 && !should_passthrough_locked()) {
        process_expired_deadlines_before_event(ev->timestamp);
        if (sm.state != CHORDIS_IDLE && !should_passthrough_locked() &&
            !chordis_binding_release_pending()) {
            bool has_binding = false;
            enum chordis_binding_kind kind =
                resolve_effective_binding_kind_locked(ev->position, NULL, &has_binding, NULL);
            if (has_binding && kind == CHORDIS_BINDING_EXTERNAL) {
                LOG_DBG("external key pos=%u pressed in state=%d → auto-flush",
                        ev->position, sm.state);
                (void)chordis_engine_flush_locked(ev->timestamp);
            }
        }
    }

    engine_unlock_and_dispatch();
    return ZMK_EV_EVENT_BUBBLE;
}
#endif /* CHORDIS_HAS_POSITION_LISTENER */

/* ── Character key events ─────────────────────────────────── */

/** Apply hold-tap config to a freshly allocated tracker and arm the timer.
 * Uses ZMK-compatible press-timestamp last_tapped for require-prior-idle-ms
 * and quick-tap-ms (spec §5.9.2 / §5.9.3). Returns true if hold was armed. */
static bool tracker_apply_hold(struct key_tracker *t,
                               const struct chordis_hold_config *hold) {
    if (!t || !hold) return false;
    t->ht_configured = true;
    const struct chordis_timing_config *cfg =
        timing_for_layer_locked(t->press_event.layer);
    /* Inherit layout/global defaults when per-key value is 0 / INHERIT. */
    enum chordis_ht_flavor flavor =
        (hold->flavor == CHORDIS_HT_FLAVOR_INHERIT)
            ? cfg->default_ht_flavor
            : hold->flavor;
    uint32_t tapping_term_ms = hold->tapping_term_ms != 0
                                   ? hold->tapping_term_ms
                                   : cfg->default_tapping_term_ms;
    uint32_t quick_tap_ms    = hold->quick_tap_ms != 0
                                   ? hold->quick_tap_ms
                                   : cfg->default_quick_tap_ms;
    uint32_t require_prior_idle_ms = hold->require_prior_idle_ms != 0
                                   ? hold->require_prior_idle_ms
                                   : cfg->default_require_prior_idle_ms;
    uint32_t hold_after_partner_release_ms =
        hold->hold_after_partner_release_ms != 0
            ? hold->hold_after_partner_release_ms
            : cfg->hold_after_partner_release_ms;

    t->ht_flavor = flavor;
    if (require_prior_idle_ms > 0 && last_tapped.valid &&
        (t->pressed_ts - last_tapped.timestamp) < (int64_t)require_prior_idle_ms) {
        LOG_DBG("require_prior_idle suppress hold pos=%d gap=%lld < %d",
                t->position,
                (long long)(t->pressed_ts - last_tapped.timestamp),
                require_prior_idle_ms);
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_PRIOR_IDLE, t,
                                t->pressed_ts - last_tapped.timestamp, -1,
                                require_prior_idle_ms, last_tapped.position);
        record_last_tapped_pos_locked(t->position, t->pressed_ts);
        return false;
    }
    if (quick_tap_ms > 0 && last_tapped.valid &&
        last_tapped.position == (int32_t)t->position &&
        (t->pressed_ts - last_tapped.timestamp) < (int64_t)quick_tap_ms) {
        LOG_DBG("quick_tap suppress hold pos=%d gap=%lld < %d",
                t->position,
                (long long)(t->pressed_ts - last_tapped.timestamp),
                quick_tap_ms);
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_QUICK_TAP, t,
                                t->pressed_ts - last_tapped.timestamp, -1,
                                quick_tap_ms, last_tapped.position);
        record_last_tapped_pos_locked(t->position, t->pressed_ts);
        return false;
    }

    t->has_hold        = true;
    t->ht_flavor       = flavor;
    t->tapping_term_ms = tapping_term_ms;
    t->quick_tap_ms    = quick_tap_ms;
    t->hold_after_partner_release_ms = hold_after_partner_release_ms;
    t->hold_binding    = hold->binding;
    t->hold_trigger_positions       = hold->hold_trigger_positions;
    t->hold_trigger_positions_count = hold->hold_trigger_positions_count;
    t->hold_trigger_on_release      =
        hold->hold_trigger_on_release || cfg->default_hold_trigger_on_release;
    t->hold_source              = HT_HOLD_NONE;
    t->first_other_pressed_pos  = -1;
    t->first_other_released_pos = -1;
    t->partner_is_combo_ambiguous = false;
    t->waiting_combo_grace      = false;
    t->combo_grace_deadline     = 0;
    t->tapping_term_deadline = t->pressed_ts + tapping_term_ms;
    if (undecided_ht == NULL) {
        undecided_ht = t;
    }
    k_work_reschedule(&t->tapping_term_timer,
                      K_MSEC(delay_until_deadline(t->tapping_term_deadline)));
    return true;
}

bool chordis_on_char_pressed_passthrough_ht(struct zmk_behavior_binding_event event,
                                            const struct chordis_hold_config *hold) {
    if (hold == NULL) {
        return false;
    }
    ENGINE_LOCK();
    chordis_engine_init_locked();
    if (chordis_binding_release_pending()) {
        ENGINE_UNLOCK();
        return false;
    }
    process_expired_deadlines_before_event(event.timestamp);
    if (chordis_binding_release_pending() || undecided_ht != NULL) {
        engine_unlock_and_dispatch();
        return false;
    }
    struct key_tracker *existing = tracker_find_by_position(event.position);
    if (existing != NULL) {
        engine_unlock_and_dispatch();
        return false;
    }
    struct key_tracker *t = tracker_alloc();
    if (t == NULL) {
        engine_unlock_and_dispatch();
        return false;
    }
    memset(t->kana, 0, sizeof(t->kana));
    t->pressed_ts = event.timestamp;
    t->position = event.position;
    t->press_event = event;
    t->passthrough_tap = true;
    t->combo_eligible = false;
    if (!tracker_apply_hold(t, hold)) {
        tracker_free(t);
        engine_unlock_and_dispatch();
        return false;
    }
    if (!char_mark_pressed(event.position, event.timestamp, true)) {
        tracker_free(t);
        engine_unlock_and_dispatch();
        return false;
    }
    engine_unlock_and_dispatch();
    return true;
}

/** Allocate + populate a tracker for the current incoming key.
 * If an unresolved tracker already occupies the same physical position (e.g.
 * rapid same-key repeat while awaiting_hold_commit or within timeout_ms),
 * commit and free the older entry first so tracker_find_by_position() stays
 * unambiguous. */
static struct key_tracker *tracker_alloc_for_key(
    const uint32_t kana[CHORDIS_KANA_SLOTS],
    struct zmk_behavior_binding_event event,
    const struct chordis_hold_config *hold,
    bool blocked_by_prior_plain) {
    struct key_tracker *existing = tracker_find_by_position(event.position);
    if (existing != NULL && existing->resolution != TRK_HOLD) {
        tracker_resolve_as_tap(existing);
        output_kana(existing->kana[0], existing->pressed_ts);
        tracker_free(existing);
    }

    struct key_tracker *t = tracker_alloc();
    if (!t) return NULL;
    memcpy(t->kana, kana, sizeof(t->kana));
    t->pressed_ts = event.timestamp;
    t->position   = event.position;
    t->press_event = event;
    t->blocked_by_prior_plain = blocked_by_prior_plain;
    if (combo_count > 0 && is_unshifted_combo_candidate(kana)) {
        t->combo_eligible = true;
        t->combo_deadline =
            event.timestamp + (int64_t)active_timing_locked()->combo_timeout_ms;
    }
    tracker_apply_hold(t, hold);
    return t;
}

/*
 * Tracker exhaustion is a recoverable configuration/runtime error, not a
 * state-machine invariant. Flush the already-buffered interaction and emit
 * the incoming key unshifted so allocation failure can never leave
 * combo_pending/CHAR_WAIT pointing at trackers which do not exist.
 */
static struct key_tracker *tracker_alloc_for_key_or_recover(
    const uint32_t kana[CHORDIS_KANA_SLOTS],
    struct zmk_behavior_binding_event event,
    const struct chordis_hold_config *hold,
    bool blocked_by_prior_plain) {
    struct key_tracker *t =
        tracker_alloc_for_key(kana, event, hold, blocked_by_prior_plain);
    if (t != NULL) {
        return t;
    }

    LOG_ERR("tracker allocation failed; flushing state and emitting pos=%u unshifted",
            event.position);
    chordis_engine_flush_locked(event.timestamp);
    output_kana(kana[0], event.timestamp);
    return NULL;
}

static void thumb_activate_slot(int slot) {
    if (slot < 0 || slot >= CHORDIS_MAX_TRACKERS || !sm.thumb_slots[slot].held) {
        sm.thumb_position = CHORDIS_NO_POSITION;
        sm.thumb_used = false;
        sm.state = CHORDIS_IDLE;
        return;
    }
    thumb_promote_active(slot);
    sm.state = CHORDIS_THUMB_HELD;
    start_watchdog();
}

static void thumb_finish_shifted_interaction_locked(uint32_t thumb_pos) {
    thumb_mark_slot_used(thumb_pos, is_oneshot_thumb_mode());
    buffered_interaction_clear();

    int eligible = thumb_newest_eligible();
    if (eligible >= 0) {
        thumb_activate_slot(eligible);
    } else {
        cancel_watchdog();
        sm.thumb_position = CHORDIS_NO_POSITION;
        sm.thumb_used = false;
        if (tracker_count_active_chars() > 0) {
            sm.state = CHORDIS_CHAR_WAIT;
            start_char_timeout();
        } else {
            sm.state = CHORDIS_IDLE;
        }
    }
}

static void handle_char_with_prefix_thumb(
    const uint32_t kana[CHORDIS_KANA_SLOTS],
    struct zmk_behavior_binding_event event,
    uint32_t thumb_pos,
    enum chordis_thumb_side side,
    int64_t thumb_ts,
    const struct zmk_behavior_binding *tap_binding,
    struct zmk_behavior_binding_event thumb_press_ev) {
    /* Character pressed during prefix thumb hold is always a tap (never HT). */
    record_last_tapped_pos_locked(event.position, event.timestamp);
    bool is_combo_cand =
        combo_count > 0 && is_shifted_combo_candidate(kana, side);

    if (is_combo_cand || is_oneshot_thumb_mode()) {
        LOG_DBG("THUMB_HELD: buffering prefix char (combo=%d oneshot=%d)",
                is_combo_cand ? 1 : 0, is_oneshot_thumb_mode() ? 1 : 0);
        /* A character pressed during prefix thumb hold is committed to its
         * shifted-tap role and must never arm hold-tap (which would otherwise
         * promote to TRK_HOLD while buffered in THUMB_CHAR_WAIT and leak a
         * stuck modifier on timeout/release). Physical ht_configured was
         * already recorded by char_mark_pressed() for quick-tap history. */
        struct key_tracker *buffered =
            tracker_alloc_for_key_or_recover(kana, event, NULL, false);
        if (buffered == NULL) {
            return;
        }
        if (is_combo_cand) {
            buffered->combo_eligible = true;
            buffered->combo_deadline =
                event.timestamp + (int64_t)active_timing_locked()->combo_timeout_ms;
        } else {
            buffered->combo_eligible = false;
        }
        if (!is_oneshot_thumb_mode()) {
            thumb_mark_slot_used(thumb_pos, false);
        }
        cancel_watchdog();
        buffered_interaction_set(buffered, thumb_pos, side, thumb_ts,
                                 tap_binding, thumb_press_ev);
        int64_t deadline = is_combo_cand
                               ? buffered->combo_deadline
                               : (buffered->pressed_ts +
                                  (int64_t)active_timing_locked()->timeout_ms);
        start_deadline_timeout(deadline);
        sm.state = CHORDIS_THUMB_CHAR_WAIT;
        return;
    }

    output_shifted_kana(kana, side, event.timestamp);
    thumb_mark_slot_used(thumb_pos, false);
    sm.state = CHORDIS_THUMB_HELD;
    start_watchdog();
}

static void handle_char_with_held_thumb(
    const uint32_t kana[CHORDIS_KANA_SLOTS],
    struct zmk_behavior_binding_event event) {
    handle_char_with_prefix_thumb(kana, event, sm.thumb_position,
                                  sm.active_thumb, sm.thumb_timestamp,
                                  &sm.thumb_tap_binding, sm.thumb_press_event);
}

static bool ensure_layout_for_event_layer_locked(zmk_keymap_layer_id_t event_layer,
                                                 int64_t timestamp) {
    if (event_layer == 0 || layout_count == 0 || layout_table == NULL) {
        return true;
    }
    int target_idx = find_layout_for_layer_locked((int)event_layer);
    uint32_t target_mask =
        (target_idx >= 0) ? layout_combo_set_mask(&layout_table[target_idx]) : 0u;
    if (target_idx == active_layout_idx && target_mask == active_combo_set_mask) {
        return true;
    }
    if (sm.state != CHORDIS_IDLE || undecided_ht != NULL ||
        tracker_count_active_chars() > 0) {
        if (chordis_engine_flush_locked(timestamp) < 0) {
            LOG_ERR("layout switch flush failed for layer=%u; suppressing press",
                    (unsigned)event_layer);
            return false;
        }
    }
    if (target_idx < 0) {
        LOG_WRN("layer %u has no zmk,chord-input-layout; using global defaults (combos disabled)",
                (unsigned)event_layer);
    }
    active_layout_idx = target_idx;
    active_combo_set_mask = target_mask;
    return true;
}

static void chordis_on_char_pressed_locked(const uint32_t kana[CHORDIS_KANA_SLOTS],
                                           struct zmk_behavior_binding_event event,
                                           const struct chordis_hold_config *hold) {
    chordis_engine_init_locked();
    if (chordis_binding_release_pending()) {
        LOG_ERR("char press suppressed while binding release is pending: pos=%d",
                event.position);
        return;
    }
    process_expired_deadlines_before_event(event.timestamp);
    if (chordis_binding_release_pending()) {
        LOG_ERR("char press suppressed after deadline resolution left a binding release pending: "
                "pos=%d", event.position);
        return;
    }
    if (!ensure_layout_for_event_layer_locked(event.layer, event.timestamp)) {
        return;
    }
    if (!char_mark_pressed(event.position, event.timestamp, hold != NULL)) {
        LOG_ERR("recovering from physical char tracker exhaustion");
        if (chordis_engine_flush_locked(event.timestamp) < 0) {
            LOG_ERR("char press suppressed after tracker recovery failed: pos=%d",
                    event.position);
            return;
        }
        /* Match logical-tracker exhaustion recovery: existing input is
         * committed first, then the overflowing key is emitted as a safe
         * unshifted tap without allocating partially-tracked state. */
        output_kana(kana[0], event.timestamp);
        return;
    }
    bool blocked_by_prior_plain =
        (hold != NULL) ? tracker_has_prior_plain_before(&event) : false;

    if (hold == NULL) {
        /* Plain (non-HT) characters always resolve as tap: record press
         * timestamp immediately so subsequent HT require-prior-idle-ms sees it
         * even while buffered. */
        record_last_tapped_pos_locked(event.position, event.timestamp);
    }

    LOG_DBG("char_pressed pos=%d state=%d kana=[0x%04x,0x%04x,0x%04x,0x%04x,0x%04x] hold=%d",
            event.position, sm.state, kana[0], kana[1], kana[2], kana[3], kana[4], hold ? 1 : 0);

    switch (sm.state) {

    case CHORDIS_IDLE: {
        int eligible = thumb_newest_eligible();
        if (eligible >= 0) {
            /* A physical eligible thumb can coexist with logical IDLE after
             * another interaction resets the state. Recompute active_thumb
             * from the currently-eligible set. */
            thumb_promote_active(eligible);
            LOG_DBG("re-entering THUMB_HELD (thumb still held, side=%d)",
                    sm.active_thumb);
            sm.state = CHORDIS_THUMB_HELD;
            handle_char_with_held_thumb(kana, event);
        } else {
            /* Buffer this character, start timer, wait for thumb */
            if (tracker_alloc_for_key_or_recover(
                    kana, event, hold, blocked_by_prior_plain) == NULL) {
                return;
            }
            start_char_timeout();
            sm.state = CHORDIS_CHAR_WAIT;
        }
        break;
    }

    case CHORDIS_CHAR_WAIT: {
        cancel_timeout();

        struct key_tracker *t1 = tracker_first();
        struct key_tracker *t2 = NULL;

        if (sm.combo_pending && !combo_pending_get_pair(&t1, &t2)) {
            LOG_ERR("invalid pending combo tracker pair; recovering");
            combo_pending_clear();
            chordis_engine_flush_locked(event.timestamp);
            output_kana(kana[0], event.timestamp);
            return;
        }

        if (t1 == NULL) {
            LOG_ERR("invalid CHAR_WAIT tracker state; recovering");
            combo_pending_clear();
            chordis_engine_flush_locked(event.timestamp);
            output_kana(kana[0], event.timestamp);
            return;
        }

        if (sm.combo_pending) {
            /* 3rd char while combo pending — try chained combo first.
             * e.g. し+濁点 → しょ intermediate, then しょ+濁点 → じょ
             * We try all pairings: (1,2)+3, (1,3)+2, (2,3)+1 */
            uint32_t chain_result = KANA_NONE;
            bool is_direct_triple = false;

            if (combo_gap_within_limit(t2->pressed_ts, event.timestamp)) {
                /* Try direct 3-key combo first (e.g. て+半濁音+い → てぃ) */
                chain_result = lookup_direct_triple(t1->kana, t2->kana, kana);
                if (chain_result != KANA_NONE) {
                    is_direct_triple = true;
                }

                /* Try combo(1,2) → intermediate → combo(intermediate, 3) */
                if (chain_result == KANA_NONE) {
                    uint32_t inter12 = lookup_any_combo(t1->kana, t2->kana);
                    if (inter12 != KANA_NONE) {
                        chain_result = lookup_chain_stage2_unshifted(inter12, kana);
                    }
                }

                /* Try combo(1,3) → intermediate → combo(intermediate, 2) */
                if (chain_result == KANA_NONE) {
                    uint32_t inter13 = lookup_any_combo(t1->kana, kana);
                    if (inter13 != KANA_NONE) {
                        chain_result = lookup_chain_stage2_unshifted(inter13, t2->kana);
                    }
                }

                /* Try combo(2,3) → intermediate → combo(intermediate, 1) */
                if (chain_result == KANA_NONE) {
                    uint32_t inter23 = lookup_any_combo(t2->kana, kana);
                    if (inter23 != KANA_NONE) {
                        chain_result = lookup_chain_stage2_unshifted(inter23, t1->kana);
                    }
                }
            }

            if (chain_result != KANA_NONE) {
                /* Chained 3-key combo resolved (e.g. じょ) */
                LOG_DBG("chained combo: → %d", chain_result);
                trace_combo_commit_locked(
                    (uint8_t)((is_direct_triple ? CHORDIS_TRACE_COMBO_DIRECT_3KEY
                                                : CHORDIS_TRACE_COMBO_CHAIN_3KEY) |
                              CHORDIS_TRACE_FLAG_BIT1),
                    event.timestamp - t2->pressed_ts,
                    t2->pressed_ts - t1->pressed_ts,
                    t1->position, t2->position, t1->kana[0], t2->kana[0],
                    chain_result, chordis_trace_encode_kana(kana[0]));
                output_combo_result(chain_result, t1->position,
                                    t1->pressed_ts, event.timestamp);
                tracker_free(t1);
                tracker_free(t2);
                combo_pending_clear();
                if (tracker_count_active_chars() == 0) {
                    int eligible = thumb_newest_eligible();
                    if (eligible >= 0) {
                        thumb_activate_slot(eligible);
                    } else {
                        sm.thumb_position = CHORDIS_NO_POSITION;
                        sm.thumb_used = false;
                        sm.state = CHORDIS_IDLE;
                    }
                } else {
                    sm.state = CHORDIS_CHAR_WAIT;
                    start_char_timeout();
                }
                break;
            }

            /* No 3-key chain — check both (t1, t2) and (t2, t3) (spec 4.6). */
            uint32_t direct12 = lookup_any_combo(t1->kana, t2->kana);
            bool t2_can_pair =
                !t2->awaiting_hold_commit && t2->combo_eligible &&
                event.timestamp < t2->combo_deadline &&
                combo_gap_within_limit(t2->pressed_ts, event.timestamp);
            uint32_t direct23 =
                t2_can_pair ? lookup_any_combo(t2->kana, kana) : KANA_NONE;

            if (direct12 == KANA_NONE && !t2->awaiting_hold_commit) {
                /* Case A: (t1, t2) was held only for potential chain. Commit t1
                 * standalone and fall through to normal 2-key matching so t2
                 * can pair with t3 (or remain intact if HT). */
                LOG_DBG("potential chain failed: commit t1 pos=%d, re-evaluate t2+t3",
                        t1->position);
                tracker_resolve_as_tap(t1);
                output_kana(t1->kana[0], t1->pressed_ts);
                tracker_free(t1);
                combo_pending_clear();
            } else if (direct12 != KANA_NONE && direct23 != KANA_NONE &&
                       (t2->pressed_ts - t1->pressed_ts) >
                           (event.timestamp - t2->pressed_ts)) {
                /* Case C (d1 > d2): t1 was an earlier rollover; commit t1
                 * standalone and form combo_pending(t2, t3). */
                LOG_DBG("3-key combo conflict d1>d2: commit t1 pos=%d, pair t2+t3",
                        t1->position);
                trace_combo_3key_cmp_locked(
                    CHORDIS_TRACE_3KEY_PREFER_23,
                    t2->pressed_ts - t1->pressed_ts,
                    event.timestamp - t2->pressed_ts, t1, t2, direct23);
                tracker_resolve_as_tap(t1);
                output_kana(t1->kana[0], t1->pressed_ts);
                tracker_free(t1);
                combo_pending_clear();
                struct key_tracker *added = tracker_alloc_for_key_or_recover(
                    kana, event, hold, blocked_by_prior_plain);
                if (added == NULL) {
                    return;
                }
                if (t2->in_use && t2 != added) {
                    combo_pending_set(t2, added);
                }
                start_char_timeout();
                break;
            } else {
                /* Case B (or Case C with d1 <= d2, or released t2): resolve
                 * (t1, t2) and buffer t3 in CHAR_WAIT. */
                if (direct12 != KANA_NONE && direct23 != KANA_NONE) {
                    trace_combo_3key_cmp_locked(
                        CHORDIS_TRACE_3KEY_KEEP_12,
                        t2->pressed_ts - t1->pressed_ts,
                        event.timestamp - t2->pressed_ts, t1, t2, direct12);
                }
                if (direct12 != KANA_NONE) {
                    trace_combo_commit_locked(
                        CHORDIS_TRACE_COMBO_3RD_KEY,
                        t2->pressed_ts - t1->pressed_ts,
                        event.timestamp - t2->pressed_ts,
                        t1->position, t2->position, t1->kana[0], t2->kana[0],
                        direct12, 0u);
                    output_combo_result(direct12, t1->position,
                                        t1->pressed_ts, event.timestamp);
                } else {
                    output_kana(t1->kana[0], t1->pressed_ts);
                    output_kana(t2->kana[0], t2->pressed_ts);
                }
                tracker_free(t1);
                tracker_free(t2);
                combo_pending_clear();
                if (tracker_alloc_for_key_or_recover(
                        kana, event, hold, blocked_by_prior_plain) == NULL) {
                    return;
                }
                start_char_timeout();
                break;
            }
        }

        uint32_t combo_result = KANA_NONE;
        struct key_tracker *combo_partner = NULL;
        if (combo_count > 0) {
            combo_partner = tracker_newest_matching(
                kana, false, event.timestamp, &combo_result);
        }

        if (combo_partner != NULL) {
            bool eager_commit =
                active_timing_locked()->combo_commit_mode ==
                    CHORDIS_COMBO_COMMIT_ON_PRESS &&
                !combo_partner->has_hold && hold == NULL &&
                !combo_pair_can_extend_to_triple_locked(
                    combo_partner->kana, kana, combo_result);
            if (eager_commit) {
                LOG_DBG("combo eager commit (on-press): → %d", combo_result);
                trace_combo_commit_locked(
                    CHORDIS_TRACE_COMBO_ON_PRESS,
                    event.timestamp - combo_partner->pressed_ts, -1,
                    combo_partner->position, event.position,
                    combo_partner->kana[0], kana[0], combo_result, 0u);
                output_combo_result(combo_result, combo_partner->position,
                                    combo_partner->pressed_ts, event.timestamp);
                tracker_free(combo_partner);
                combo_pending_clear();
                transition_after_char_resolution_locked();
            } else {
                /* Direct combo found — buffer 2nd char and wait for release,
                 * a potential 3rd key that could chain (e.g. し+る→しょ,
                 * then しょ+濁点→じょ), or hold-tap resolution. */
                LOG_DBG("combo pending (direct): %d", combo_result);
                struct key_tracker *added = tracker_alloc_for_key_or_recover(
                    kana, event, hold, blocked_by_prior_plain);
                if (added == NULL) {
                    return;
                }
                if (combo_partner->in_use && combo_partner != added) {
                    combo_pending_set(combo_partner, added);
                }
                start_char_timeout();
                /* Stay in CHAR_WAIT */
            }
        } else if (combo_count > 0 &&
                   (combo_partner = tracker_newest_matching(
                        kana, true, event.timestamp, NULL)) != NULL) {
            /* No direct combo, but a 3rd key could form a chain
             * (e.g. る+濁点: combo(し,る)=しょ → combo(しょ,濁点)=じょ).
             * Buffer both and wait. */
            LOG_DBG("combo pending (potential chain)");
            struct key_tracker *added = tracker_alloc_for_key_or_recover(
                kana, event, hold, blocked_by_prior_plain);
            if (added == NULL) {
                return;
            }
            if (combo_partner->in_use && combo_partner != added) {
                combo_pending_set(combo_partner, added);
            }
            start_char_timeout();
            /* Stay in CHAR_WAIT */
        } else {
            /* No combo possible. Check whether a registered combo was rejected
             * only due to combo-max-gap-ms / combo-timeout-ms (trace only). */
            trace_combo_gap_reject_check_locked(kana, event.position, event.timestamp);
            /* Flush the buffered plain tracker (if any)
             * as unshifted, but PRESERVE any HT-UNDECIDED trackers — they
             * are independent mod-in-flight sidecars (Slice D-2 multi-mod).
             * Then buffer the new key. */
            struct key_tracker *plain = tracker_first_plain();
            if (plain) {
                output_kana(plain->kana[0], plain->pressed_ts);
                tracker_free(plain);
            }
            if (tracker_alloc_for_key_or_recover(
                    kana, event, hold, blocked_by_prior_plain) == NULL) {
                return;
            }
            start_char_timeout();
            /* Stay in CHAR_WAIT */
        }
        break;
    }

    case CHORDIS_CHAR_THUMB_WAIT: {
        /* 2nd char arrived while char+thumb are buffered.
         * First check if char1+char2 form a shifted combo (3-key simultaneous).
         * If not, fall back to d1/d2 partition (spec 5.4.2).
         * Shift source is the frozen buffered_thumb_side — immune to any
         * active_thumb promotion that happened since this state was entered. */
        cancel_timeout();

        struct key_tracker *t1 = buffered_interaction_tracker();
        enum chordis_thumb_side bside = sm.buffered_thumb_side;

        if (t1 == NULL) {
            LOG_ERR("invalid CHAR_THUMB_WAIT tracker state; recovering");
            chordis_engine_flush_locked(event.timestamp);
            output_kana(kana[0], event.timestamp);
            return;
        }

        uint32_t combo_result = KANA_NONE;
        if (combo_count > 0 &&
            combo_gap_within_limit(t1->pressed_ts, event.timestamp)) {
            combo_result = lookup_shifted_combo(t1->kana, kana, bside);
        }

        if (combo_result != KANA_NONE) {
            LOG_DBG("CHAR_THUMB_WAIT combo: → %d", combo_result);
            trace_combo_commit_locked(
                (uint8_t)(CHORDIS_TRACE_COMBO_THUMB | CHORDIS_TRACE_FLAG_BIT0),
                event.timestamp - t1->pressed_ts, -1,
                t1->position, event.position, t1->kana[0], kana[0],
                combo_result, chordis_trace_encode_shift(bside));
            output_combo_result(combo_result, t1->position,
                                t1->pressed_ts, event.timestamp);
            tracker_free(t1);
            thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
        } else {
            trace_shifted_combo_gap_reject_locked(t1, kana, event.position,
                                                  bside, event.timestamp);
            int64_t d1 = sm.buffered_thumb_ts - t1->pressed_ts;
            int64_t d2 = event.timestamp - sm.buffered_thumb_ts;

            LOG_DBG("5.3 partition: d1=%lld d2=%lld", d1, d2);
            trace_thumb_3key_cmp_locked(
                (d1 <= d2) ? CHORDIS_TRACE_THUMB_CMP_FIRST
                           : CHORDIS_TRACE_THUMB_CMP_SECOND,
                false, d1, d2, t1, sm.buffered_thumb_position, bside);

            if (d1 <= d2) {
                trace_thumb_postfix_locked(CHORDIS_TRACE_POSTFIX_CHAR_D1,
                                           d1, t1, sm.buffered_thumb_position, bside);
                /* char1 + thumb = shifted, char2 → new CHAR_WAIT.
                 * Buffered interaction resolves here — mark the thumb used
                 * (and consumed in oneshot mode) so the next interaction
                 * resolves cleanly. */
                output_shifted_kana(t1->kana, bside, t1->pressed_ts);
                tracker_free(t1);
                thumb_mark_slot_used(sm.buffered_thumb_position,
                                     is_oneshot_thumb_mode());
                if (tracker_alloc_for_key_or_recover(
                        kana, event, hold, blocked_by_prior_plain) == NULL) {
                    return;
                }
                start_char_timeout();
                buffered_interaction_clear();
                sm.state = CHORDIS_CHAR_WAIT;
            } else {
                /* char1 = unshifted, char2 + thumb = shifted (spec 5.3 / 5.5).
                 * Follow prefix-thumb rules so oneshot and combo candidates
                 * enter THUMB_CHAR_WAIT while continuous ordinary characters
                 * emit immediately. */
                uint32_t bpos = sm.buffered_thumb_position;
                int64_t bts = sm.buffered_thumb_ts;
                struct zmk_behavior_binding btap = sm.buffered_thumb_tap_binding;
                struct zmk_behavior_binding_event bev = sm.buffered_thumb_press_event;
                output_kana(t1->kana[0], t1->pressed_ts);
                tracker_free(t1);
                buffered_interaction_clear();
                handle_char_with_prefix_thumb(kana, event, bpos, bside, bts,
                                              &btap, bev);
            }
        }
        break;
    }

    case CHORDIS_THUMB_HELD: {
        handle_char_with_held_thumb(kana, event);
        break;
    }

    case CHORDIS_THUMB_CHAR_WAIT: {
        /* 2nd char while thumb+char buffered — check for shifted combo first.
         * Frozen shift source from the buffered interaction. */
        cancel_timeout();
        struct key_tracker *t1 = buffered_interaction_tracker();
        enum chordis_thumb_side bside = sm.buffered_thumb_side;
        uint32_t bpos = sm.buffered_thumb_position;
        if (t1 == NULL) {
            LOG_ERR("invalid THUMB_CHAR_WAIT tracker state; recovering");
            chordis_engine_flush_locked(event.timestamp);
            output_kana(kana[0], event.timestamp);
            return;
        }
        uint32_t combo_result = KANA_NONE;
        if (combo_count > 0 &&
            combo_gap_within_limit(t1->pressed_ts, event.timestamp)) {
            combo_result = lookup_shifted_combo(t1->kana, kana, bside);
        }

        if (combo_result != KANA_NONE) {
            LOG_DBG("shifted combo: → %d", combo_result);
            trace_combo_commit_locked(
                (uint8_t)(CHORDIS_TRACE_COMBO_THUMB | CHORDIS_TRACE_FLAG_BIT0),
                event.timestamp - t1->pressed_ts, -1,
                t1->position, event.position, t1->kana[0], kana[0],
                combo_result, chordis_trace_encode_shift(bside));
            output_combo_result(combo_result, t1->position,
                                t1->pressed_ts, event.timestamp);
            tracker_free(t1);
            thumb_finish_shifted_interaction_locked(bpos);
        } else {
            trace_shifted_combo_gap_reject_locked(t1, kana, event.position,
                                                  bside, event.timestamp);
            if (is_oneshot_thumb_mode()) {
                /* NICOLA S5 + M2 ON: commit M1+O1 shifted, consume O1, and enter
                 * CHAR_WAIT (S2) with M2 (preserving M2's hold-tap config). */
                output_shifted_kana(t1->kana, bside, t1->pressed_ts);
                tracker_free(t1);
                thumb_mark_slot_used(bpos, true);
                buffered_interaction_clear();
                if (tracker_alloc_for_key_or_recover(
                        kana, event, hold, blocked_by_prior_plain) == NULL) {
                    return;
                }
                start_char_timeout();
                sm.state = CHORDIS_CHAR_WAIT;
            } else {
                /* continuous mode: no combo — output buffered shifted, then new
                 * char shifted with the same side, and stay in THUMB_HELD. */
                output_shifted_kana(t1->kana, bside, t1->pressed_ts);
                output_shifted_kana(kana, bside, event.timestamp);
                tracker_free(t1);
                thumb_finish_shifted_interaction_locked(bpos);
            }
        }
        break;
    }
    }
}

void chordis_on_char_pressed(const uint32_t kana[CHORDIS_KANA_SLOTS],
                             struct zmk_behavior_binding_event event,
                             const struct chordis_hold_config *hold) {
    ENGINE_LOCK();
    chordis_on_char_pressed_locked(kana, event, hold);
    engine_unlock_and_dispatch();
}

static void chordis_on_char_released_locked(struct zmk_behavior_binding_event event) {
    chordis_engine_init_locked();
    if (chordis_binding_release_pending()) {
        defer_tracked_release_event(
            DEFERRED_CHAR_RELEASE, CHORDIS_SHIFT_0, event);
        return;
    }
    process_expired_deadlines_before_event(event.timestamp);
    if (chordis_binding_release_pending()) {
        defer_tracked_release_event(
            DEFERRED_CHAR_RELEASE, CHORDIS_SHIFT_0, event);
        return;
    }
    LOG_DBG("char_released pos=%d state=%d", event.position, sm.state);

    (void)char_mark_released(event.position);
    reschedule_unblocked_prior_plain_holds();

    /* Hold-tap: if this position has a HOLD-resolved or passthrough-tap
     * tracker, release its active binding and free the tracker. */
    {
        struct key_tracker *th = tracker_find_by_position(event.position);
        if (th && th->pt_tap_active && th->resolution != TRK_HOLD) {
            uint32_t saved_pos = th->position;
            int64_t saved_ts = th->pressed_ts;
            struct zmk_behavior_binding binding = th->pt_tap_binding;
            struct zmk_behavior_binding_event rel_ev = event;
            rel_ev.layer = (zmk_keymap_layer_id_t)th->pt_tap_layer;
            th->pt_tap_active = false;
            tracker_free(th);
            drain_actions_while_locked();
            LOG_DBG("releasing passthrough-tap at pos=%d (ts=%lld)", saved_pos, (long long)saved_ts);
            ENGINE_UNLOCK();
            (void)chordis_binding_release_or_defer(&binding, rel_ev);
            ENGINE_LOCK();
            return;
        }
        if (th && th->resolution == TRK_HOLD) {
            uint32_t saved_pos = th->position;
            int64_t saved_ts = th->pressed_ts;
            struct zmk_behavior_binding binding = th->hold_binding;

            drain_actions_while_locked();
            LOG_DBG("releasing hold at pos=%d", event.position);
            ENGINE_UNLOCK();
            int ret = zmk_behavior_invoke_binding(&binding, event, false);
            ENGINE_LOCK();

            if (!th->in_use || th->position != saved_pos ||
                th->pressed_ts != saved_ts || th->resolution != TRK_HOLD) {
                return;
            }
            if (ret < 0) {
                LOG_ERR("hold release failed: pos=%d err=%d; retrying",
                        event.position, ret);
                th->hold_release_pending = true;
                th->hold_release_attempts = 0;
                k_work_reschedule(&th->tapping_term_timer, K_MSEC(10));
                return;
            }
            tracker_free(th);
            if (tracker_count_active_chars() == 0 && !thumb_any_eligible()) {
                cancel_timeout();
                cancel_watchdog();
                combo_pending_clear();
                sm.thumb_position = CHORDIS_NO_POSITION;
                sm.thumb_used = false;
                sm.state = CHORDIS_IDLE;
            }
            /* Deferred auto-off dismissal: if a previous shortcut press armed
             * pending_auto_off and no hold-tap modifiers remain, the user has
             * fully released the chord — now is the safe moment to deactivate
             * the nicola layer and emit LANG2 with no modifier collision. */
            if (chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE) {
                schedule_pending_off_locked(event.timestamp);
            }
            return;
        }
    }

    /* A completed thumb/combo interaction may coexist with unrelated
     * HT-undecided sidecars. THUMB_HELD has no buffered character of its own,
     * so a tracked release here belongs to such a sidecar and must resolve as
     * its tap instead of being discarded by the global thumb state. */
    if (sm.state == CHORDIS_THUMB_HELD) {
        struct key_tracker *sidecar = tracker_find_by_position(event.position);
        if (sidecar != NULL && sidecar->resolution != TRK_HOLD) {
            tracker_resolve_as_tap(sidecar);
            output_kana(sidecar->kana[0], sidecar->pressed_ts);
            tracker_free(sidecar);
            return;
        }
    }

    /* Buffered thumb interactions may coexist with unrelated HT-undecided
     * sidecars. Their releases resolve only the sidecar and must not terminate
     * or replace the position captured by the buffered interaction. */
    if (sm.state == CHORDIS_CHAR_THUMB_WAIT ||
        sm.state == CHORDIS_THUMB_CHAR_WAIT) {
        struct key_tracker *sidecar =
            tracker_find_by_position(event.position);
        if (sidecar != NULL &&
            !tracker_is_buffered_interaction(sidecar) &&
            sidecar->resolution != TRK_HOLD) {
            tracker_resolve_as_tap(sidecar);
            output_kana(sidecar->kana[0], sidecar->pressed_ts);
            tracker_free(sidecar);
            return;
        }
    }

    /* CHAR_WAIT + combo_pending: a combo key was released.
     * Default: resolve immediately — release means "done participating."
     *
     * Slice D-1 hold-after-partner-release balanced exception: if
     * releasing a plain (non-HT) tracker while another tracker is
     * HT-UNDECIDED, we don't yet know whether this is a combo or a held
     * mod. Schedule a hold_commit_timer (hold_after_partner_release_ms);
     * if HT releases within the window,
     * combo wins; if not, HT becomes HOLD and the plain is dropped
     * (passthrough placeholder until base-layer binding plumbing). */
    if (sm.state == CHORDIS_CHAR_WAIT && sm.combo_pending) {

        struct key_tracker *released_t = tracker_find_by_position(event.position);
        if (!combo_pending_contains(released_t)) {
            goto combo_release_done;
        }

        struct key_tracker *pair_first = NULL;
        struct key_tracker *pair_second = NULL;
        bool has_pair = combo_pending_get_pair(&pair_first, &pair_second);
        struct key_tracker *other =
            has_pair ? (pair_first == released_t ? pair_second : pair_first)
                     : NULL;
        bool pair_has_undecided_ht =
            (other != NULL && other->has_hold &&
             other->resolution == TRK_UNDECIDED);

        /* Earlier plain + later HT is a rolling tap/hold ambiguity (spec §5.9.4):
         *   - crossing rollover: commit earlier plain standalone, keep HT
         *   - simultaneous: wait grace period (under balanced without clamping
         *     to tapping-term-ms; under tap-preferred max(tt, release+grace)):
         *     if HT releases in grace -> combo; else commit plain kana then HOLD. */
        if (released_t != NULL && !released_t->has_hold &&
            pair_has_undecided_ht && tracker_precedes(released_t, other)) {
            int rr = combo_crossing_rollover_reason(released_t->pressed_ts,
                                                    other->pressed_ts,
                                                    event.timestamp);
            if (rr >= 0) {
                LOG_DBG("combo crossing rollover (plain before HT): pos=%d standalone",
                        released_t->position);
                trace_combo_rollover_locked(
                    (uint8_t)rr,
                    other->pressed_ts - released_t->pressed_ts,
                    event.timestamp - other->pressed_ts,
                    released_t->position, other->position,
                    released_t->kana[0], other->kana[0],
                    lookup_any_combo(released_t->kana, other->kana));
                output_kana(released_t->kana[0], released_t->pressed_ts);
                tracker_free(released_t);
                combo_pending_clear();
                sm.state = CHORDIS_CHAR_WAIT;
                start_char_timeout();
                return;
            }
            int other_index = (int)(other - sm.chars);
            int64_t deadline;
            if (other->ht_flavor == CHORDIS_HT_FLAVOR_BALANCED) {
                uint32_t grace_ms = other->hold_after_partner_release_ms <= 1
                                        ? 0
                                        : other->hold_after_partner_release_ms;
                deadline = event.timestamp + (int64_t)grace_ms;
            } else {
                int64_t tapping_deadline =
                    other->pressed_ts + (int64_t)other->tapping_term_ms;
                int64_t grace_deadline =
                    event.timestamp +
                    (int64_t)other->hold_after_partner_release_ms;
                deadline = tapping_deadline > grace_deadline
                               ? tapping_deadline
                               : grace_deadline;
            }
            released_t->awaiting_hold_commit = true;
            released_t->released_ts = event.timestamp;
            released_t->hold_commit_ht_mask = 1u << other_index;
            released_t->hold_commit_delay_ms =
                deadline > event.timestamp ? (uint32_t)(deadline - event.timestamp) : 0;
            released_t->hold_commit_deadline = deadline;
            if (deadline <= event.timestamp) {
                hold_commit_handler_locked(
                    (struct k_work *)&released_t->hold_commit_timer);
            } else {
                k_work_reschedule(
                    &released_t->hold_commit_timer,
                    K_MSEC(delay_until_deadline(deadline)));
            }
            return;
        }

        cancel_timeout();
        struct key_tracker *t1 = NULL;
        struct key_tracker *t2 = NULL;
        if (!combo_pending_get_pair(&t1, &t2)) {
            LOG_ERR("invalid combo tracker state on release; recovering");
            combo_pending_clear();
            chordis_engine_flush_locked(event.timestamp);
            return;
        }
        uint32_t result = lookup_any_combo(t1->kana, t2->kana);
        int crossing_rr = (released_t == t1)
                              ? combo_crossing_rollover_reason(
                                    t1->pressed_ts, t2->pressed_ts, event.timestamp)
                              : -1;
        if (released_t == t1 && !t2->awaiting_hold_commit &&
            (result == KANA_NONE || crossing_rr >= 0)) {
            LOG_DBG("combo t1 release (%s): pos=%d standalone, keep pos=%d",
                    result == KANA_NONE ? "potential chain" : "crossing rollover",
                    t1->position, t2->position);
            trace_combo_rollover_locked(
                (result == KANA_NONE) ? CHORDIS_TRACE_ROLLOVER_CHAIN_ONLY
                                      : (uint8_t)crossing_rr,
                t2->pressed_ts - t1->pressed_ts,
                event.timestamp - t2->pressed_ts,
                t1->position, t2->position, t1->kana[0], t2->kana[0], result);
            output_kana(t1->kana[0], t1->pressed_ts);
            tracker_free(t1);
            combo_pending_clear();
            sm.state = CHORDIS_CHAR_WAIT;
            start_char_timeout();
            return;
        }
        if (released_t == t2 && t1->awaiting_hold_commit && t2->has_hold) {
            trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_GRACE_RESCUED, t2,
                                    event.timestamp - t2->pressed_ts,
                                    event.timestamp - t1->released_ts,
                                    t2->hold_after_partner_release_ms,
                                    (int32_t)t1->position);
        }
        if (result != KANA_NONE) {
            if (released_t == t1) {
                trace_combo_commit_locked(
                    CHORDIS_TRACE_COMBO_CROSS_OK,
                    t2->pressed_ts - t1->pressed_ts,
                    event.timestamp - t2->pressed_ts,
                    t1->position, t2->position, t1->kana[0], t2->kana[0],
                    result,
                    (uint8_t)active_timing_locked()->combo_sequential_ratio_threshold);
            } else {
                trace_combo_commit_locked(
                    CHORDIS_TRACE_COMBO_NESTED_RELEASE,
                    t2->pressed_ts - t1->pressed_ts, -1,
                    t1->position, t2->position, t1->kana[0], t2->kana[0],
                    result, 0u);
            }
            output_combo_result(result, t1->position,
                                t1->pressed_ts, event.timestamp);
        } else {
            output_kana(t1->kana[0], t1->pressed_ts);
            output_kana(t2->kana[0], t2->pressed_ts);
        }
        tracker_free(t1);
        tracker_free(t2);
        combo_pending_clear();
        if (tracker_count_active_chars() == 0) {
            int eligible = thumb_newest_eligible();
            if (eligible >= 0) {
                thumb_activate_slot(eligible);
            } else {
                sm.thumb_position = CHORDIS_NO_POSITION;
                sm.thumb_used = false;
                sm.state = CHORDIS_IDLE;
            }
        } else {
            sm.state = CHORDIS_CHAR_WAIT;
            start_char_timeout();
        }
        return;
    }

combo_release_done:

    /* CHAR_WAIT (single char, no combo_pending):
     * - If tracker still has_hold (e.g. direct engine call without position
     *   listener), resolve as TAP now.
     * - Combo candidates emit standalone immediately on release (spec §5.2.2).
     * - Non-combo characters (including resolved HTs, spec §5.2.3) emit
     *   immediately if their timeout_ms window already elapsed while held;
     *   otherwise they stay in CHAR_WAIT for the remaining timeout_ms window
     *   so a Postfix thumb shift can still pair with them. */
    if (sm.state == CHORDIS_CHAR_WAIT) {
        struct key_tracker *t = tracker_find_by_position(event.position);
        if (tracker_is_kana_active(t)) {
            if (t->has_hold) {
                tracker_resolve_as_tap(t);
            }
            bool is_combo_cand =
                combo_count > 0 && is_unshifted_combo_candidate(t->kana);
            bool postfix_expired =
                t->char_timeout_expired ||
                (event.timestamp - t->pressed_ts) >= (int64_t)active_timing_locked()->timeout_ms;
            if (is_combo_cand || postfix_expired) {
                output_kana(t->kana[0], t->pressed_ts);
                tracker_free(t);
                transition_after_char_resolution_locked();
                return;
            }
            start_char_timeout();
            return;
        }
    }

    /* THUMB_CHAR_WAIT: char released while thumb+char buffered → commit shifted */
    if (sm.state == CHORDIS_THUMB_CHAR_WAIT) {
        struct key_tracker *t = tracker_find_by_position(event.position);
        if (tracker_is_buffered_interaction(t)) {
            cancel_timeout();
            LOG_DBG("char released in THUMB_CHAR_WAIT: commit shifted");
            output_shifted_kana(t->kana, sm.buffered_thumb_side, t->pressed_ts);
            tracker_free(t);
            thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
            return;
        }
    }

    if (sm.state != CHORDIS_CHAR_THUMB_WAIT) {
        return;
    }

    /* Only the buffered char's release is meaningful */
    struct key_tracker *tch = tracker_find_by_position(event.position);
    if (!tracker_is_buffered_interaction(tch)) {
        return;
    }

    /* Sequential typing detection (spec 5.4).
     * t1 = char ON → thumb ON
     * t2 = thumb ON → char OFF (overlap)
     * If t2 is very short or t1 >> t2, the user typed sequentially
     * (char first, then thumb for space), not simultaneously. */
    int64_t t1 = sm.buffered_thumb_ts - tch->pressed_ts;
    int64_t t2 = event.timestamp - sm.buffered_thumb_ts;

    const struct chordis_timing_config *cfg = active_timing_locked();
    LOG_DBG("5.4 sequential check: t1=%lld t2=%lld thresh=%d min=%d",
            t1, t2, cfg->sequential_ratio_threshold,
            cfg->sequential_min_overlap_ms);

    bool sequential = false;
    uint8_t seq_outcome = CHORDIS_TRACE_SEQ_SIMULTANEOUS;
    if (t2 < cfg->sequential_min_overlap_ms) {
        /* Overlap too short — always sequential */
        sequential = true;
        seq_outcome = CHORDIS_TRACE_SEQ_MIN_OVERLAP;
    } else if (t1 > (int64_t)t2 * cfg->sequential_ratio_threshold) {
        /* t1 >> t2 — sequential */
        sequential = true;
        seq_outcome = CHORDIS_TRACE_SEQ_RATIO;
    }
    trace_thumb_seq_check_locked(seq_outcome, false, t1, t2, tch,
                                 sm.buffered_thumb_position,
                                 sm.buffered_thumb_side);

    if (sequential) {
        cancel_timeout();
        LOG_DBG("5.4 sequential: char unshifted, thumb to THUMB_HELD");
        uint32_t bpos = sm.buffered_thumb_position;
        output_kana(tch->kana[0], tch->pressed_ts);
        tracker_free(tch);
        buffered_interaction_clear();
        int bslot = thumb_find_slot_by_position(bpos);
        if (bslot >= 0) {
            sm.thumb_slots[bslot].used = false;
            sm.thumb_slots[bslot].consumed = false;
            thumb_activate_slot(bslot);
        } else {
            transition_after_char_resolution_locked();
        }
    }
}

void chordis_on_char_released(struct zmk_behavior_binding_event event) {
    ENGINE_LOCK();
    chordis_on_char_released_locked(event);
    engine_unlock_and_dispatch();
}

/* ── Thumb key events ─────────────────────────────────────── */

static void chordis_on_thumb_pressed_locked(enum chordis_thumb_side side,
                                            const struct zmk_behavior_binding *tap,
                                            struct zmk_behavior_binding_event event) {
    chordis_engine_init_locked();
    if (chordis_binding_release_pending()) {
        LOG_ERR("thumb press suppressed while binding release is pending: pos=%d",
                event.position);
        return;
    }
    process_expired_deadlines_before_event(event.timestamp);
    if (chordis_binding_release_pending()) {
        LOG_ERR("thumb press suppressed after deadline resolution left a binding release pending: "
                "pos=%d", event.position);
        return;
    }
    if (!ensure_layout_for_event_layer_locked(event.layer, event.timestamp)) {
        return;
    }

    LOG_DBG("thumb_pressed side=%d state=%d ts=%lld", side, sm.state, event.timestamp);

    /* Always record the physical press so overlap tracking and promotion
     * see every thumb, even when the state-machine branch below ignores
     * second/later thumbs for logical purposes. */
    if (!thumb_mark_pressed(side, tap, event)) {
        LOG_ERR("recovering from physical thumb tracker exhaustion");
        if (chordis_engine_flush_locked(event.timestamp) < 0 ||
            !thumb_mark_pressed(side, tap, event)) {
            LOG_ERR("thumb press suppressed after tracker recovery failed: pos=%d",
                    event.position);
            return;
        }
    }

    int new_slot = thumb_find_slot_by_position(event.position);

    switch (sm.state) {

    case CHORDIS_IDLE:
        /* Thumb down — enter shift mode */
        thumb_activate_slot(new_slot);
        break;

    case CHORDIS_CHAR_WAIT: {
        struct key_tracker *postfix_target = NULL;
        struct key_tracker *combo_first = NULL;
        struct key_tracker *combo_second = NULL;

        if (sm.combo_pending) {
            if (!combo_pending_get_pair(&combo_first, &combo_second)) {
                LOG_ERR("invalid combo tracker state on thumb press; recovering");
                combo_pending_clear();
                (void)chordis_engine_flush_locked(event.timestamp);
                return;
            }

            bool first_accepts = tracker_accepts_postfix_thumb(
                combo_first, event.timestamp);
            bool second_accepts = tracker_accepts_postfix_thumb(
                combo_second, event.timestamp);

            if (first_accepts && second_accepts) {
                /* The whole fixed combo group is inside the postfix window.
                 * Keep it indivisible and resolve it with this thumb below. */
                postfix_target = combo_first;
            } else {
                /* A thumb may not claim only part of a fixed combo. Dissolve
                 * the group first. If neither member is eligible, preserve
                 * the already-established character combo as unshifted.
                 * Otherwise the newest eligible tracker is selected below
                 * and every earlier tracker is committed standalone. */
                if (release_held_trackers(event.timestamp) < 0) {
                    LOG_ERR("postfix combo split suppressed while hold release "
                            "is pending");
                    return;
                }
                combo_pending_clear();
                if (!first_accepts && !second_accepts) {
                    uint32_t result =
                        lookup_any_combo(combo_first->kana, combo_second->kana);
                    if (result != KANA_NONE) {
                        output_combo_result(result, combo_first->position,
                                            combo_first->pressed_ts,
                                            event.timestamp);
                    } else {
                        output_kana(combo_first->kana[0],
                                    combo_first->pressed_ts);
                        output_kana(combo_second->kana[0],
                                    combo_second->pressed_ts);
                    }
                    tracker_free(combo_first);
                    tracker_free(combo_second);
                }

                postfix_target =
                    tracker_newest_for_postfix(event.timestamp);
                if (postfix_target != NULL) {
                    flush_unresolved_trackers_before_as_kana(postfix_target);
                }
            }
        } else {
            /* Multiple HT sidecars may coexist in CHAR_WAIT. Pair the thumb
             * with the temporally closest eligible tracker, not the oldest
             * record in the table. */
            postfix_target =
                tracker_newest_for_postfix(event.timestamp);
        }

        /* Hold extension may keep stale HT trackers alive beyond timeout_ms.
         * If no tracker is eligible for this postfix thumb, flush the old
         * input and begin a fresh thumb episode. */
        if (postfix_target == NULL) {
            LOG_DBG("thumb arrived with no tracker inside timeout_ms — "
                    "flush stale input, fresh THUMB_HELD");
            if (chordis_trace_active_for(CHORDIS_SYNC_TRACE_CAT_THUMB)) {
                struct key_tracker *late_t = NULL;
                for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
                    struct key_tracker *cand = &sm.chars[i];
                    if (tracker_is_kana_active(cand) &&
                        (late_t == NULL || tracker_precedes(late_t, cand))) {
                        late_t = cand;
                    }
                }
                if (late_t != NULL) {
                    trace_thumb_postfix_locked(
                        CHORDIS_TRACE_POSTFIX_MISS_TIMEOUT,
                        event.timestamp - late_t->pressed_ts, late_t,
                        event.position, side);
                }
            }
            cancel_timeout();
            /* Release any TRK_HOLD-resolved hold bindings first so their HID
             * modifier (e.g. LCTRL from a home-row-mod) does not get smeared
             * onto the kana romaji we are about to emit for the remaining
             * trackers. Without this, a thumb arriving long after an
             * already-resolved hold-tap would emit something like "C-h C-i"
             * for a buffered KANA_HI tracker. */
            if (release_held_trackers(event.timestamp) < 0) {
                LOG_ERR("late thumb press suppressed while hold release is pending");
                return;
            }
            /* Flush all in-use trackers as unshifted kana, oldest first.
             * tracker_free cancels per-tracker tapping_term / hold_commit timers. */
            for (;;) {
                struct key_tracker *t = tracker_first();
                if (t == NULL) break;
                output_kana(t->kana[0], t->pressed_ts);
                tracker_free(t);
            }
            combo_pending_clear();
            thumb_activate_slot(new_slot);
            break;
        }

        cancel_timeout();
        thumb_promote_active(new_slot);
        if (sm.combo_pending) {
            /* Two chars buffered + thumb → resolve shifted combo */
            struct key_tracker *t1 = combo_first;
            struct key_tracker *t2 = combo_second;
            /* Thumb participation commits both keys to their tap roles. Their
             * hold timers must not later reinterpret the completed combo. */
            tracker_resolve_as_tap(t1);
            tracker_resolve_as_tap(t2);
            uint32_t result = lookup_shifted_combo(t1->kana, t2->kana, side);
            if (result == KANA_NONE) {
                result = lookup_any_combo(t1->kana, t2->kana);
            }
            if (result != KANA_NONE) {
                LOG_DBG("combo+thumb: → %d", result);
                trace_combo_commit_locked(
                    (uint8_t)(CHORDIS_TRACE_COMBO_THUMB | CHORDIS_TRACE_FLAG_BIT0),
                    t2->pressed_ts - t1->pressed_ts,
                    event.timestamp - t2->pressed_ts,
                    t1->position, t2->position, t1->kana[0], t2->kana[0],
                    result, chordis_trace_encode_shift(side));
                output_combo_result(result, t1->position,
                                    t1->pressed_ts, event.timestamp);
            } else {
                /* No combo — flush both as shifted */
                output_shifted_kana(t1->kana, side, t1->pressed_ts);
                output_shifted_kana(t2->kana, side, t2->pressed_ts);
            }
            tracker_free(t1);
            tracker_free(t2);
            combo_pending_clear();
            thumb_finish_shifted_interaction_locked(event.position);
        } else {
            /* Single char buffered + thumb → enter intermediate state.
             * Defer output until 2nd char, char release, or timeout
             * (5.3/5.4). */
            struct key_tracker *t1 = postfix_target;
            tracker_resolve_as_tap(t1);
            buffered_interaction_set(t1, event.position, side, event.timestamp,
                                     tap, event);
            start_deadline_timeout(event.timestamp + (int64_t)active_timing_locked()->timeout_ms);
            sm.state = CHORDIS_CHAR_THUMB_WAIT;
        }
        break;
    }

    case CHORDIS_CHAR_THUMB_WAIT: {
        /* Spec 5.7 (NICOLA S4 + O2 ON): commit buffered char+O1 and start
         * fresh THUMB_HELD with O2. Ignore duplicate press on same position. */
        if (event.position == sm.buffered_thumb_position) {
            break;
        }
        cancel_timeout();
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1) {
            trace_thumb_postfix_locked(
                CHORDIS_TRACE_POSTFIX_OTHER_THUMB,
                sm.buffered_thumb_ts - t1->pressed_ts, t1,
                sm.buffered_thumb_position, sm.buffered_thumb_side);
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        thumb_mark_slot_used(sm.buffered_thumb_position, is_oneshot_thumb_mode());
        buffered_interaction_clear();
        thumb_activate_slot(new_slot);
        break;
    }

    case CHORDIS_THUMB_HELD: {
        /* Spec 5.7 (NICOLA S3 + O2 ON & continuous last-pressed active):
         * If the previously active thumb is still unused, emit its tap now
         * so chronological order (Space -> shifted char, or Space x2) is
         * preserved, then switch active shift to the newly pressed thumb. */
        if (event.position == sm.thumb_position) {
            break;
        }
        int old_slot = thumb_find_slot_by_position(sm.thumb_position);
        if (old_slot >= 0 && !sm.thumb_slots[old_slot].used) {
            output_thumb_tap_slot(old_slot, event.timestamp);
            sm.thumb_slots[old_slot].used = true;
            if (is_oneshot_thumb_mode()) {
                sm.thumb_slots[old_slot].consumed = true;
            }
        }
        thumb_activate_slot(new_slot);
        break;
    }

    case CHORDIS_THUMB_CHAR_WAIT: {
        /* Thumb+char buffered, another thumb arrives:
         * - oneshot: NICOLA 5.4.2 Process B (repartition within timeout-ms).
         * - continuous: commit buffered char+O1 and switch active thumb to O2. */
        if (event.position == sm.buffered_thumb_position) {
            break;
        }
        cancel_timeout();
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1 == NULL) {
            LOG_ERR("invalid THUMB_CHAR_WAIT tracker on 2nd thumb; recovering");
            buffered_interaction_clear();
            thumb_activate_slot(new_slot);
            break;
        }

        if (is_oneshot_thumb_mode()) {
            uint32_t to_ms = active_timing_locked()->timeout_ms;
            int64_t t1_gap = t1->pressed_ts - sm.buffered_thumb_ts;
            int64_t t2_gap = event.timestamp - t1->pressed_ts;
            LOG_DBG("5.6 Process B: t1=%lld t2=%lld timeout=%u",
                    t1_gap, t2_gap, to_ms);

            if (t1_gap < (int64_t)to_ms && t2_gap < (int64_t)to_ms) {
                trace_thumb_3key_cmp_locked(
                    (t1_gap > t2_gap) ? CHORDIS_TRACE_THUMB_CMP_SECOND
                                      : CHORDIS_TRACE_THUMB_CMP_FIRST,
                    true, t1_gap, t2_gap, t1,
                    (t1_gap > t2_gap) ? event.position : sm.buffered_thumb_position,
                    (t1_gap > t2_gap) ? side : sm.buffered_thumb_side);
            }

            if (t1_gap < (int64_t)to_ms &&
                t2_gap < (int64_t)to_ms &&
                t1_gap > t2_gap) {
                /* t1 > t2: O1 is standalone tap, M1 pairs with O2 in S4. */
                output_thumb_tap_for(&sm.buffered_thumb_tap_binding,
                                     sm.buffered_thumb_press_event,
                                     sm.buffered_thumb_position,
                                     sm.buffered_thumb_ts,
                                     event.timestamp);
                thumb_mark_slot_used(sm.buffered_thumb_position, true);
                thumb_promote_active(new_slot);
                buffered_interaction_set(t1, event.position, side,
                                         event.timestamp, tap, event);
                start_deadline_timeout(event.timestamp + (int64_t)to_ms);
                sm.state = CHORDIS_CHAR_THUMB_WAIT;
                break;
            }
        }

        /* t1 <= t2, slow prefix (t1 >= timeout-ms), late O2, or continuous:
         * commit M1+O1 shifted and begin THUMB_HELD with O2. */
        output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
        tracker_free(t1);
        thumb_mark_slot_used(sm.buffered_thumb_position,
                             is_oneshot_thumb_mode());
        buffered_interaction_clear();
        thumb_activate_slot(new_slot);
        break;
    }
    }
}

void chordis_on_thumb_pressed(enum chordis_thumb_side side,
                              const struct zmk_behavior_binding *tap,
                              struct zmk_behavior_binding_event event) {
    ENGINE_LOCK();
    chordis_on_thumb_pressed_locked(side, tap, event);
    engine_unlock_and_dispatch();
}

static void chordis_on_thumb_released_locked(enum chordis_thumb_side side,
                                             struct zmk_behavior_binding_event event) {
    chordis_engine_init_locked();
    if (chordis_binding_release_pending()) {
        defer_tracked_release_event(DEFERRED_THUMB_RELEASE, side, event);
        return;
    }
    process_expired_deadlines_before_event(event.timestamp);
    if (chordis_binding_release_pending()) {
        defer_tracked_release_event(DEFERRED_THUMB_RELEASE, side, event);
        return;
    }
    LOG_DBG("thumb_released side=%d state=%d thumb_used=%d",
            side, sm.state, sm.thumb_used);

    /* Capture per-slot state before clearing physical tracking so we know
     * whether this specific thumb was unused and can emit its own tap. */
    int rel_slot = thumb_find_slot_by_position(event.position);
    bool rel_found = rel_slot >= 0;
    bool rel_used = rel_found ? sm.thumb_slots[rel_slot].used : true;
    int64_t rel_pressed_ts = rel_found ? sm.thumb_slots[rel_slot].pressed_ts : 0;
    struct zmk_behavior_binding rel_tap = {0};
    struct zmk_behavior_binding_event rel_press_ev = event;
    if (rel_found) {
        rel_tap = sm.thumb_slots[rel_slot].tap_binding;
        rel_press_ev = sm.thumb_slots[rel_slot].press_event;
    }

    thumb_mark_released(event.position);

    switch (sm.state) {
    case CHORDIS_CHAR_THUMB_WAIT: {
        if (event.position != sm.buffered_thumb_position) {
            if (rel_found && !rel_used) {
                output_thumb_tap_for(&rel_tap, rel_press_ev, event.position,
                                     rel_pressed_ts, event.timestamp);
            }
            return;
        }
        /* Buffered thumb released while char+thumb buffered — commit shifted
         * using the frozen buffered side. */
        cancel_timeout();
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1) {
            trace_thumb_postfix_locked(
                CHORDIS_TRACE_POSTFIX_THUMB_UP,
                sm.buffered_thumb_ts - t1->pressed_ts, t1,
                sm.buffered_thumb_position, sm.buffered_thumb_side);
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
        break;
    }

    case CHORDIS_THUMB_CHAR_WAIT: {
        if (event.position != sm.buffered_thumb_position) {
            if (rel_found && !rel_used) {
                output_thumb_tap_for(&rel_tap, rel_press_ev, event.position,
                                     rel_pressed_ts, event.timestamp);
            }
            return;
        }
        /* Buffered thumb released in THUMB_CHAR_WAIT:
         * - oneshot with t1 < timeout-ms: symmetric sequential detection (5.4 / Process D)
         * - otherwise: commit buffered char as shifted. */
        cancel_timeout();
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (is_oneshot_thumb_mode() && t1 != NULL) {
            const struct chordis_timing_config *cfg = active_timing_locked();
            int64_t t1_gap = t1->pressed_ts - sm.buffered_thumb_ts;
            int64_t t2_overlap = event.timestamp - t1->pressed_ts;
            bool sequential = false;
            uint8_t seq_outcome = CHORDIS_TRACE_SEQ_SLOW_PREFIX;
            if (t1_gap < (int64_t)cfg->timeout_ms) {
                seq_outcome = CHORDIS_TRACE_SEQ_SIMULTANEOUS;
                if (t2_overlap < (int64_t)cfg->sequential_min_overlap_ms) {
                    sequential = true;
                    seq_outcome = CHORDIS_TRACE_SEQ_MIN_OVERLAP;
                } else if (t1_gap >
                           t2_overlap * (int64_t)cfg->sequential_ratio_threshold) {
                    sequential = true;
                    seq_outcome = CHORDIS_TRACE_SEQ_RATIO;
                }
            }
            trace_thumb_seq_check_locked(seq_outcome, true, t1_gap, t2_overlap,
                                         t1, sm.buffered_thumb_position,
                                         sm.buffered_thumb_side);
            if (sequential) {
                LOG_DBG("5.4 Process D sequential: thumb tap, char to CHAR_WAIT "
                        "(t1=%lld t2=%lld)", t1_gap, t2_overlap);
                output_thumb_tap_for(&sm.buffered_thumb_tap_binding,
                                     sm.buffered_thumb_press_event,
                                     sm.buffered_thumb_position,
                                     sm.buffered_thumb_ts,
                                     event.timestamp);
                buffered_interaction_clear();
                int eligible = thumb_newest_eligible();
                if (eligible >= 0) {
                    thumb_promote_active(eligible);
                } else {
                    sm.thumb_position = CHORDIS_NO_POSITION;
                    sm.thumb_used = false;
                }
                sm.state = CHORDIS_CHAR_WAIT;
                start_char_timeout();
                return;
            }
        }
        if (t1) {
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
        break;
    }

    case CHORDIS_THUMB_HELD:
        if (event.position != sm.thumb_position) {
            if (rel_found && !rel_used) {
                output_thumb_tap_for(&rel_tap, rel_press_ev, event.position,
                                     rel_pressed_ts, event.timestamp);
            }
            return;
        }
        if (rel_found && !rel_used) {
            output_thumb_tap_for(&rel_tap, rel_press_ev, event.position,
                                 rel_pressed_ts, event.timestamp);
        }
        {
            int promoted = thumb_newest_eligible();
            if (promoted >= 0) {
                thumb_promote_active(promoted);
            } else {
                cancel_watchdog();
                sm.thumb_position = CHORDIS_NO_POSITION;
                sm.thumb_used = false;
                if (tracker_count_active_chars() > 0) {
                    sm.state = CHORDIS_CHAR_WAIT;
                    start_char_timeout();
                } else {
                    sm.state = CHORDIS_IDLE;
                }
            }
        }
        break;

    default:
        /* IDLE / CHAR_WAIT — physical tracking was already updated above. */
        if (event.position == sm.thumb_position) {
            int promoted = thumb_newest_eligible();
            if (promoted >= 0) {
                thumb_promote_active(promoted);
            } else {
                sm.thumb_position = CHORDIS_NO_POSITION;
                sm.thumb_used = false;
            }
        }
        break;
    }
}

void chordis_on_thumb_released(enum chordis_thumb_side side,
                               struct zmk_behavior_binding_event event) {
    ENGINE_LOCK();
    chordis_on_thumb_released_locked(side, event);
    engine_unlock_and_dispatch();
}

void chordis_engine_resume_after_binding_release(void) {
    ENGINE_LOCK();

    while (!chordis_binding_release_pending()) {
        int index = deferred_release_first();
        if (index < 0) {
            break;
        }

        struct deferred_release_event deferred =
            sm.deferred_releases[index];
        memset(&sm.deferred_releases[index], 0,
               sizeof(sm.deferred_releases[index]));

        if (deferred.type == DEFERRED_CHAR_RELEASE) {
            chordis_on_char_released_locked(deferred.event);
        } else {
            chordis_on_thumb_released_locked(deferred.thumb_side,
                                             deferred.event);
        }
        drain_actions_while_locked();
    }

    /* Releases earlier than a deadline have now had their chance to resolve
     * as taps. Any deadline which is still due at current uptime may safely
     * commit before the next external input arrives. */
    if (!chordis_binding_release_pending() &&
        deferred_release_first() < 0) {
        if (sm.deferred_release_recovery_needed) {
            recover_deferred_release_overflow_locked(k_uptime_get());
        } else {
            process_expired_deadlines_before_event(k_uptime_get());
        }
        drain_actions_while_locked();
    }

    if (!chordis_binding_release_pending() &&
        chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE) {
        schedule_pending_off_locked(k_uptime_get());
    }

    engine_unlock_and_dispatch();
}

/* ── Flush (for mode switch) ──────────────────────────────── */

static int chordis_engine_flush_locked(int64_t timestamp) {
    chordis_engine_init_locked();
    LOG_DBG("flush state=%d", sm.state);

    if (chordis_binding_release_pending()) {
        LOG_ERR("flush deferred while a binding release retry is pending");
        return -EAGAIN;
    }

    /* Resolve any undecided HT to TAP and drain captured events safely before
     * flushing (spec §14.4), so no captured keydown is lost or left stuck. */
    while (undecided_ht != NULL) {
        resolve_undecided_ht_as_tap_locked(undecided_ht, false, timestamp);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        if (ht_captured_events[0].active) {
            ENGINE_UNLOCK();
            ht_replay_captured_unlocked();
            ENGINE_LOCK();
        }
#endif
    }

    /* Release any TRK_HOLD-resolved hold bindings BEFORE the normal flush
     * branch runs, and free those trackers so the CHAR_WAIT kana-flush path
     * below does not spuriously output their kana as unshifted.
     *
     * Without this, a flush (e.g. from auto-off while the user is holding a
     * home-row-mod key combined with a shortcut) would leave the HID modifier
     * stuck down: tracker_clear_all() would zero the tracker and the physical
     * key release, arriving after the layer is off, would hit the base-layer
     * binding instead of routing through chordis_on_char_released. */
    int ret = release_held_trackers(timestamp);
    if (ret < 0) {
        LOG_ERR("flush deferred while hold release is pending: err=%d", ret);
        return ret;
    }

    cancel_timeout();
    cancel_watchdog();

    switch (sm.state) {
    case CHORDIS_CHAR_WAIT: {
        struct key_tracker *t1 = tracker_first();
        if (sm.combo_pending) {
            struct key_tracker *t2 = NULL;
            if (!combo_pending_get_pair(&t1, &t2)) {
                LOG_ERR("invalid combo tracker state during flush");
                combo_pending_clear();
                t1 = NULL;
            } else {
                uint32_t result = lookup_any_combo(t1->kana, t2->kana);
                if (result != KANA_NONE) {
                    output_combo_result(result, t1->position,
                                        t1->pressed_ts, timestamp);
                } else {
                    output_kana(t1->kana[0], t1->pressed_ts);
                    output_kana(t2->kana[0], t2->pressed_ts);
                }
                tracker_free(t1);
                tracker_free(t2);
            }
            combo_pending_clear();
        }
        /* CHAR_WAIT can contain independent HT-undecided sidecars alongside a
         * pending combo. Flush every remaining tracker in logical press order;
         * tracker_clear_all() below must never silently discard one. */
        for (;;) {
            struct key_tracker *t = tracker_first();
            if (t == NULL) {
                break;
            }
            output_kana(t->kana[0], t->pressed_ts);
            tracker_free(t);
        }
        break;
    }
    case CHORDIS_CHAR_THUMB_WAIT: {
        /* Flush during char+thumb wait — output as shifted using the frozen
         * buffered side. */
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1) {
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        break;
    }
    case CHORDIS_THUMB_CHAR_WAIT: {
        /* Flush during thumb+char combo wait — output buffered shifted */
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1) {
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        break;
    }
    case CHORDIS_THUMB_HELD:
        /* Flush is an explicit abort (mode-switch / auto-off). If the active
         * thumb was unused, emit its tap — the flush itself ends the hold. */
        if (!sm.thumb_used && sm.thumb_position != CHORDIS_NO_POSITION) {
            output_thumb_tap_for(&sm.thumb_tap_binding, sm.thumb_press_event,
                                 sm.thumb_position, sm.thumb_timestamp,
                                 timestamp);
        }
        break;
    case CHORDIS_IDLE:
        break;
    }

    /* Buffered thumb interactions may have unrelated undecided HT sidecars.
     * Recover every remaining character in logical order instead of silently
     * discarding it when the tracker table is cleared. */
    for (;;) {
        struct key_tracker *t = tracker_first();
        if (t == NULL) {
            break;
        }
        output_kana(t->kana[0], t->pressed_ts);
        tracker_free(t);
    }

    tracker_clear_all();
    combo_pending_clear();
    buffered_interaction_clear();
    char_clear_all_physical();
    thumb_clear_all_physical();
    sm.thumb_position = CHORDIS_NO_POSITION;
    sm.thumb_used = false;
    sm.state = CHORDIS_IDLE;
    return 0;
}

int chordis_engine_flush(int64_t timestamp) {
    ENGINE_LOCK();
    int ret = chordis_engine_flush_locked(timestamp);
    engine_unlock_and_dispatch();
    return ret;
}

static bool is_hold_active_locked(void);

static int chordis_engine_cancel_locked(void) {
    chordis_engine_init_locked();
    LOG_DBG("cancel state=%d", sm.state);

    if (chordis_binding_release_pending()) {
        LOG_ERR("cancel deferred while a binding release retry is pending");
        return -EAGAIN;
    }
    if (is_hold_active_locked()) {
        LOG_ERR("cancel deferred while a hold-tap action is active");
        return -EBUSY;
    }

    cancel_timeout();
    cancel_watchdog();
    undecided_ht = NULL;
    ht_clear_captured_locked();
    tracker_clear_all();
    combo_pending_clear();
    buffered_interaction_clear();
    char_clear_all_physical();
    thumb_clear_all_physical();
    sm.thumb_position = CHORDIS_NO_POSITION;
    sm.thumb_used = false;
    sm.state = CHORDIS_IDLE;
    return 0;
}

int chordis_engine_cancel(int64_t timestamp) {
    (void)timestamp;
    ENGINE_LOCK();
    int ret = chordis_engine_cancel_locked();
    engine_unlock_and_dispatch();
    return ret;
}

int chordis_engine_commit_before_external_binding(int64_t timestamp) {
    return chordis_engine_flush(timestamp);
}

/* ── Timer (CHAR_WAIT and CHAR_THUMB_WAIT) ───────────────── */

static void start_char_timeout(void) {
    int64_t deadline = sm.combo_pending ? sm.combo_deadline : 0;

    if (!sm.combo_pending) {
        for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
            struct key_tracker *t = &sm.chars[i];
            if (!tracker_is_kana_active(t) || t->awaiting_hold_commit) {
                continue;
            }

            int64_t candidate_deadline = 0;
            if (t->combo_eligible) {
                candidate_deadline = t->combo_deadline;
            } else if (!t->char_timeout_expired) {
                candidate_deadline =
                    t->pressed_ts + (int64_t)active_timing_locked()->timeout_ms;
            }
            if (candidate_deadline > 0 &&
                (deadline == 0 || candidate_deadline < deadline)) {
                deadline = candidate_deadline;
            }
        }
    }

    if (deadline <= 0) {
        cancel_timeout();
        return;
    }

    int64_t now = k_uptime_get();
    uint32_t delay_ms =
        deadline > now ? (uint32_t)(deadline - now) : 0;
    sm.timeout_deadline = deadline;
    LOG_DBG("start_char_timeout deadline=%lld delay_ms=%d",
            (long long)deadline, delay_ms);
    k_work_reschedule(&sm.timeout_work, K_MSEC(delay_ms));
}

static void start_deadline_timeout(int64_t deadline) {
    int64_t now = k_uptime_get();
    uint32_t delay_ms = deadline > now ? (uint32_t)(deadline - now) : 0;
    sm.timeout_deadline = deadline;
    LOG_DBG("start_deadline_timeout deadline=%lld delay_ms=%d",
            (long long)deadline, delay_ms);
    k_work_reschedule(&sm.timeout_work, K_MSEC(delay_ms));
}

static void cancel_timeout(void) {
    sm.timeout_deadline = 0;
    k_work_cancel_delayable(&sm.timeout_work);
}

static void timeout_handler_locked(struct k_work *work) {
    int64_t now = k_uptime_get();
    LOG_DBG("timeout state=%d ts=%lld deadline=%lld",
            sm.state, now, sm.timeout_deadline);

    if (sm.timeout_deadline <= 0) {
        return;
    }
    if (chordis_binding_release_pending()) {
        k_work_reschedule(&sm.timeout_work, K_MSEC(10));
        return;
    }

    /* k_work_cancel_delayable() is asynchronous. A callback from a previous
     * interaction may already be running and waiting for the engine mutex
     * while a new interaction reuses timeout_work. Never let that stale
     * callback resolve the new state before its absolute deadline. */
    if (now < sm.timeout_deadline) {
        k_work_reschedule(&sm.timeout_work,
                          K_MSEC(sm.timeout_deadline - now));
        return;
    }
    sm.timeout_deadline = 0;

    switch (sm.state) {
    case CHORDIS_CHAR_WAIT: {
        if (sm.combo_pending) {
            struct key_tracker *t1 = NULL;
            struct key_tracker *t2 = NULL;
            if (!combo_pending_get_pair(&t1, &t2)) {
                LOG_ERR("invalid combo tracker state during timeout");
                combo_pending_clear();
                (void)chordis_engine_flush_locked(now);
                break;
            }

            /* A released plain partner gives an undecided hold-tap until its
             * effective hold-commit deadline. combo-timeout-ms must neither
             * truncate that grace nor win a same-deadline callback race. */
            struct key_tracker *hold_commit = NULL;
            if (t1->awaiting_hold_commit) {
                hold_commit = t1;
            }
            if (t2->awaiting_hold_commit &&
                (hold_commit == NULL ||
                 t2->hold_commit_deadline >
                     hold_commit->hold_commit_deadline)) {
                hold_commit = t2;
            }
            if (hold_commit != NULL) {
                if (now < hold_commit->hold_commit_deadline) {
                    sm.timeout_deadline =
                        hold_commit->hold_commit_deadline;
                    k_work_reschedule(
                        &sm.timeout_work,
                        K_MSEC(hold_commit->hold_commit_deadline - now));
                    return;
                }
                k_work_cancel_delayable(
                    &hold_commit->hold_commit_timer);
                hold_commit_handler_locked(
                    (struct k_work *)&hold_commit->hold_commit_timer);
                return;
            }

            uint32_t result = lookup_any_combo(t1->kana, t2->kana);
            if (result != KANA_NONE) {
                trace_combo_commit_locked(
                    CHORDIS_TRACE_COMBO_TIMEOUT_COMMIT,
                    t2->pressed_ts - t1->pressed_ts, -1,
                    t1->position, t2->position, t1->kana[0], t2->kana[0],
                    result, 0u);
                output_combo_result(result, t1->position, t1->pressed_ts, now);
            } else {
                output_kana(t1->kana[0], t1->pressed_ts);
                output_kana(t2->kana[0], t2->pressed_ts);
            }
            tracker_free(t1);
            tracker_free(t2);
            combo_pending_clear();
        } else {
            /* Close every tracker whose own acceptance window is due. An HT
             * tracker remains alive for its independent tap/hold decision;
             * only its character-combo eligibility expires here. */
            for (;;) {
                struct key_tracker *due = NULL;
                for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
                    struct key_tracker *t = &sm.chars[i];
                    if (!tracker_is_kana_active(t) || t->awaiting_hold_commit) {
                        continue;
                    }
                    int64_t deadline =
                        t->combo_eligible
                            ? t->combo_deadline
                            : (!t->char_timeout_expired
                                   ? t->pressed_ts +
                                         (int64_t)active_timing_locked()->timeout_ms
                                   : 0);
                    if (deadline <= 0 || now < deadline) {
                        continue;
                    }
                    if (due == NULL || tracker_precedes(t, due)) {
                        due = t;
                    }
                }
                if (due == NULL) {
                    break;
                }

                if (due->combo_eligible) {
                    trace_combo_timeout_locked(due, now);
                    due->combo_eligible = false;
                    if (due->has_hold) {
                        /* Spec 5.2.2: for hold-tap combo candidates, combo
                         * timeout ends only combo eligibility; hold-tap
                         * resolution continues independently. */
                        continue;
                    }
                    /* Spec 5.2.2: plain combo candidate commits standalone
                     * immediately on combo-timeout-ms expiry even when
                     * combo-timeout-ms < timeout-ms. */
                    due->char_timeout_expired = true;
                    output_kana(due->kana[0], due->pressed_ts);
                    tracker_free(due);
                    continue;
                }
                due->char_timeout_expired = true;
                if (due->has_hold) {
                    continue;
                }
                output_kana(due->kana[0], due->pressed_ts);
                tracker_free(due);
            }
        }

        if (tracker_count_active_chars() == 0) {
            int eligible = thumb_newest_eligible();
            if (eligible >= 0) {
                thumb_activate_slot(eligible);
            } else {
                sm.thumb_position = CHORDIS_NO_POSITION;
                sm.thumb_used = false;
                sm.state = CHORDIS_IDLE;
            }
        } else {
            sm.state = CHORDIS_CHAR_WAIT;
            start_char_timeout();
        }
        break;
    }

    case CHORDIS_CHAR_THUMB_WAIT: {
        /* No 2nd char arrived in time → commit char+thumb as shifted.
         * continuous returns to THUMB_HELD; oneshot consumes thumb → IDLE. */
        struct key_tracker *t1 = buffered_interaction_tracker();
        if (t1) {
            trace_thumb_postfix_locked(
                CHORDIS_TRACE_POSTFIX_TIMEOUT,
                sm.buffered_thumb_ts - t1->pressed_ts, t1,
                sm.buffered_thumb_position, sm.buffered_thumb_side);
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
        break;
    }

    case CHORDIS_THUMB_CHAR_WAIT: {
        struct key_tracker *t1 = buffered_interaction_tracker();
        /* No combo partner / 2nd thumb arrived → output buffered shifted kana.
         * continuous returns to THUMB_HELD; oneshot consumes thumb → IDLE. */
        LOG_DBG("THUMB_CHAR_WAIT timeout → output shifted");
        if (t1) {
            output_shifted_kana(t1->kana, sm.buffered_thumb_side, t1->pressed_ts);
            tracker_free(t1);
        }
        thumb_finish_shifted_interaction_locked(sm.buffered_thumb_position);
        break;
    }

    default:
        break;
    }
}

/* ── Watchdog (THUMB_HELD recovery for BLE event drops) ──── */

static void start_watchdog(void) {
    uint32_t wd_ms = active_timing_locked()->thumb_watchdog_ms;
    sm.watchdog_deadline = k_uptime_get() + (int64_t)wd_ms;
    LOG_DBG("start_watchdog %dms", wd_ms);
    k_work_reschedule(&sm.watchdog_work, K_MSEC(wd_ms));
}

static void cancel_watchdog(void) {
    sm.watchdog_deadline = 0;
    k_work_cancel_delayable(&sm.watchdog_work);
}

/* ── Hold-tap support ─────────────────────────────────────── */

static bool is_hold_active_locked(void) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use && sm.chars[i].resolution == TRK_HOLD) {
            return true;
        }
    }
    return false;
}

bool chordis_is_hold_active(void) {
    ENGINE_LOCK();
    bool active = is_hold_active_locked();
    ENGINE_UNLOCK();
    return active;
}

static void transition_after_char_resolution_locked(void) {
    if (tracker_count_active_chars() == 0) {
        cancel_timeout();
        combo_pending_clear();
        int eligible = thumb_newest_eligible();
        if (eligible >= 0) {
            thumb_activate_slot(eligible);
        } else {
            sm.thumb_position = CHORDIS_NO_POSITION;
            sm.thumb_used = false;
            sm.state = CHORDIS_IDLE;
        }
    } else if (sm.state == CHORDIS_CHAR_WAIT) {
        start_char_timeout();
    }
}

static void tapping_term_handler_locked(struct k_work *work) {
    /* Linear scan — small N (CHORDIS_MAX_TRACKERS) */
    struct key_tracker *t = NULL;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use && sm.chars[i].has_hold &&
            (struct k_work *)&sm.chars[i].tapping_term_timer == work) {
            t = &sm.chars[i];
            break;
        }
    }
    if (!t) {
        return;
    }
    if (chordis_binding_release_pending()) {
        k_work_reschedule(&t->tapping_term_timer, K_MSEC(10));
        return;
    }
    if (t->hold_release_pending) {
        uint32_t saved_pos = t->position;
        int64_t saved_ts = t->pressed_ts;
        struct zmk_behavior_binding binding = t->hold_binding;
        struct zmk_behavior_binding_event ev =
            tracker_event_at(t, k_uptime_get());

        drain_actions_while_locked();
        ENGINE_UNLOCK();
        int ret = zmk_behavior_invoke_binding(&binding, ev, false);
        ENGINE_LOCK();

        if (!t->in_use || t->position != saved_pos ||
            t->pressed_ts != saved_ts || !t->hold_release_pending) {
            return;
        }
        if (ret < 0) {
            t->hold_release_attempts++;
            if (t->hold_release_attempts >= CHORDIS_HOLD_RELEASE_RETRY_MAX_ATTEMPTS) {
                LOG_ERR("hold release retry abandoned after %u attempts: pos=%d err=%d",
                        t->hold_release_attempts, t->position, ret);
                tracker_free(t);
                transition_after_char_resolution_locked();
                if (chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE) {
                    schedule_pending_off_locked(ev.timestamp);
                }
                recover_deferred_release_overflow_locked(ev.timestamp);
            } else {
                LOG_ERR("hold release retry failed: pos=%d err=%d (%u/%u)",
                        t->position, ret, t->hold_release_attempts,
                        CHORDIS_HOLD_RELEASE_RETRY_MAX_ATTEMPTS);
                k_work_reschedule(&t->tapping_term_timer, K_MSEC(10));
            }
        } else {
            LOG_DBG("hold release retry succeeded: pos=%d", t->position);
            tracker_free(t);
            if (chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE) {
                schedule_pending_off_locked(ev.timestamp);
            }
            recover_deferred_release_overflow_locked(ev.timestamp);
        }
        return;
    }
    if (t->resolution != TRK_UNDECIDED) {
        return;
    }
    if (!char_position_held(t->position)) {
        LOG_WRN("tapping_term fired for released pos=%d; resolving as tap",
                t->position);
        bool is_pt_tap = t->passthrough_tap;
        resolve_undecided_ht_as_tap_locked(t, false, k_uptime_get());
        if (!is_pt_tap && t->in_use) {
            output_kana(t->kana[0], t->pressed_ts);
            tracker_free(t);
            transition_after_char_resolution_locked();
        }
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        ENGINE_UNLOCK();
        ht_replay_captured_unlocked();
        ENGINE_LOCK();
#endif
        return;
    }
    int64_t now = k_uptime_get();
    if (now < t->tapping_term_deadline) {
        k_work_reschedule(&t->tapping_term_timer,
                          K_MSEC(t->tapping_term_deadline - now));
        return;
    }
    int64_t tt_ts = t->pressed_ts + t->tapping_term_ms;
    if (t->blocked_by_prior_plain &&
        tracker_has_active_prior_plain_before(t)) {
        LOG_DBG("tapping_term fired: pos=%d blocked by prior plain → stay UNDECIDED",
                t->position);
        return;
    }
    if (t->waiting_combo_grace && tt_ts < t->combo_grace_deadline) {
        LOG_DBG("tapping_term fired: pos=%d deferred by combo grace until %lld",
                t->position, (long long)t->combo_grace_deadline);
        return;
    }
    int64_t latest_partner_grace_deadline = -1;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *plain = &sm.chars[i];
        int t_index = (int)(t - sm.chars);
        if (!plain->in_use || !plain->awaiting_hold_commit ||
            !(plain->hold_commit_ht_mask & (1u << t_index))) {
            continue;
        }
        int64_t grace_deadline =
            plain->released_ts + (int64_t)t->hold_after_partner_release_ms;
        if (grace_deadline > latest_partner_grace_deadline) {
            latest_partner_grace_deadline = grace_deadline;
        }
    }
    if (latest_partner_grace_deadline > tt_ts) {
        LOG_DBG("tapping_term fired: pos=%d deferred by partner grace until %lld",
                t->position, (long long)latest_partner_grace_deadline);
        return;
    }

    enum ht_decision_status decision =
        decide_ht_locked(t, HT_TIMER_EVENT, tt_ts);
    if (decision == HT_STATUS_TAP) {
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_TAP_POSITIONAL, t,
                                tt_ts - t->pressed_ts, -1, t->tapping_term_ms,
                                t->first_other_pressed_pos);
        resolve_undecided_ht_as_tap_locked(t, false, tt_ts);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        ENGINE_UNLOCK();
        ht_replay_captured_unlocked();
        ENGINE_LOCK();
#endif
        return;
    }
    if (decision == HT_STATUS_HOLD_TIMER || decision == HT_STATUS_HOLD_INTERRUPT) {
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_HOLD_TIMER, t,
                                tt_ts - t->pressed_ts, -1, t->tapping_term_ms,
                                t->first_other_pressed_pos);
        bool need_replay =
            resolve_undecided_ht_as_hold_locked(t, tt_ts, HT_HOLD_TIMER);
        drain_actions_while_locked();
#if CHORDIS_HAS_POSITION_LISTENER
        if (need_replay) {
            ENGINE_UNLOCK();
            ht_replay_captured_unlocked();
            ENGINE_LOCK();
        }
#else
        (void)need_replay;
#endif
    }
}

/* hold_commit_timer callback:
 *   1. On an undecided HT tracker with waiting_combo_grace: resolves combo/thumb
 *      conflict grace (spec §5.9.6).
 *   2. On an awaiting_hold_commit prior-plain tracker: commits the prior plain
 *      as kana before promoting the following HT to HOLD (spec §5.9.4). */
static void hold_commit_handler_locked(struct k_work *work) {
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use && sm.chars[i].waiting_combo_grace &&
            (struct k_work *)&sm.chars[i].hold_commit_timer == work) {
            ht_combo_grace_handler_locked(&sm.chars[i]);
            return;
        }
    }

    struct key_tracker *plain = NULL;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        if (sm.chars[i].in_use && sm.chars[i].awaiting_hold_commit &&
            (struct k_work *)&sm.chars[i].hold_commit_timer == work) {
            plain = &sm.chars[i];
            break;
        }
    }
    if (!plain) {
        return;
    }
    if (chordis_binding_release_pending()) {
        k_work_reschedule(&plain->hold_commit_timer, K_MSEC(10));
        return;
    }
    int64_t now = k_uptime_get();
    if (now < plain->hold_commit_deadline) {
        k_work_reschedule(&plain->hold_commit_timer,
                          K_MSEC(plain->hold_commit_deadline - now));
        return;
    }
    plain->awaiting_hold_commit = false;

    uint32_t plain_pos = plain->position;
    int64_t plain_pressed_ts = plain->pressed_ts;
    int64_t plain_released_ts = plain->released_ts;
    uint32_t plain_kana0 = plain->kana[0];
    uint32_t ht_mask = plain->hold_commit_ht_mask;
    int64_t hold_ts = plain->released_ts + plain->hold_commit_delay_ms;

    /* Prior plain belongs to the roll before the HT key: commit it as kana
     * before pressing the hold binding so no modifier smears onto it. */
    output_kana(plain_kana0, plain_pressed_ts);
    tracker_free(plain);
    combo_pending_clear();

    bool any_replayed = false;
    for (int i = 0; i < CHORDIS_MAX_TRACKERS; i++) {
        struct key_tracker *t = &sm.chars[i];
        if (!(ht_mask & (1u << i)) ||
            !t->in_use || !t->has_hold || t->resolution != TRK_UNDECIDED ||
            !char_position_held(t->position)) {
            continue;
        }
        trace_ht_resolve_locked(CHORDIS_TRACE_HT_HOLD_GRACE_EXPIRED, t,
                                hold_ts - t->pressed_ts,
                                hold_ts - plain_released_ts,
                                t->hold_after_partner_release_ms,
                                (int32_t)plain_pos);
        enum ht_hold_source src = (t->ht_flavor == CHORDIS_HT_FLAVOR_BALANCED)
                                      ? HT_HOLD_INTERRUPT
                                      : HT_HOLD_TIMER;
        bool need_replay = resolve_undecided_ht_as_hold_locked(t, hold_ts, src);
        drain_actions_while_locked();
        if (need_replay) {
            any_replayed = true;
        }
    }

#if CHORDIS_HAS_POSITION_LISTENER
    if (any_replayed) {
        ENGINE_UNLOCK();
        ht_replay_captured_unlocked();
        ENGINE_LOCK();
    }
#else
    (void)any_replayed;
#endif
    (void)plain_pos;
    transition_after_char_resolution_locked();
}

static void watchdog_handler_locked(struct k_work *work) {
    int64_t now = k_uptime_get();
    if (sm.watchdog_deadline <= 0) {
        return;
    }
    if (chordis_binding_release_pending()) {
        k_work_reschedule(&sm.watchdog_work, K_MSEC(10));
        return;
    }
    if (now < sm.watchdog_deadline) {
        k_work_reschedule(&sm.watchdog_work,
                          K_MSEC(sm.watchdog_deadline - now));
        return;
    }
    sm.watchdog_deadline = 0;

    if (sm.state != CHORDIS_THUMB_HELD) {
        return;
    }

    LOG_WRN("watchdog: THUMB_HELD timeout — expiring held thumbs and resetting to IDLE");

    /*
     * A missing release event is indistinguishable from an unusually long
     * inactive hold. The watchdog is explicitly the recovery boundary:
     * expire every remembered thumb so stale physical state cannot shift all
     * subsequent characters forever. A still-held physical thumb must be
     * released and pressed again to begin a fresh shift episode.
     */
    thumb_clear_all_physical();
    sm.thumb_position = CHORDIS_NO_POSITION;
    sm.thumb_used = false;
    buffered_interaction_clear();
    sm.state = CHORDIS_IDLE;
}

/* ── Romaji output table ──────────────────────────────────── */

/*
 * Each kana ID maps to a romaji string (up to 5 characters).
 * The OS IME in romaji input mode converts these to kana.
 *
 * Convention: nihon-shiki (si, ti, tu, hu) which all major Japanese
 * IMEs accept. x-prefix for small kana (xa, xtu) and portable
 * decomposed spellings (uxi/uxe/uxo, toxu/doxu, dixe, tuxa, kuxa..kuxwa,
 * guxa..guxwa) for extended kana.
 */
static const char * const romaji_table[KANA_COUNT] = {
    [KANA_NONE] = "",
    /* Vowels */
    [KANA_A]  = "a",   [KANA_I]  = "i",   [KANA_U]  = "u",
    [KANA_E]  = "e",   [KANA_O]  = "o",
    /* K-row */
    [KANA_KA] = "ka",  [KANA_KI] = "ki",  [KANA_KU] = "ku",
    [KANA_KE] = "ke",  [KANA_KO] = "ko",
    /* S-row */
    [KANA_SA] = "sa",  [KANA_SI] = "si",  [KANA_SU] = "su",
    [KANA_SE] = "se",  [KANA_SO] = "so",
    /* T-row */
    [KANA_TA] = "ta",  [KANA_TI] = "ti",  [KANA_TU] = "tu",
    [KANA_TE] = "te",  [KANA_TO] = "to",
    /* N-row */
    [KANA_NA] = "na",  [KANA_NI] = "ni",  [KANA_NU] = "nu",
    [KANA_NE] = "ne",  [KANA_NO] = "no",
    /* H-row */
    [KANA_HA] = "ha",  [KANA_HI] = "hi",  [KANA_HU] = "hu",
    [KANA_HE] = "he",  [KANA_HO] = "ho",
    /* M-row */
    [KANA_MA] = "ma",  [KANA_MI] = "mi",  [KANA_MU] = "mu",
    [KANA_ME] = "me",  [KANA_MO] = "mo",
    /* Y-row */
    [KANA_YA] = "ya",  [KANA_YU] = "yu",  [KANA_YO] = "yo",
    /* R-row */
    [KANA_RA] = "ra",  [KANA_RI] = "ri",  [KANA_RU] = "ru",
    [KANA_RE] = "re",  [KANA_RO] = "ro",
    /* W + N */
    [KANA_WA] = "wa",  [KANA_WO] = "wo",  [KANA_NN] = "nn",
    /* Dakuten (voiced) */
    [KANA_GA] = "ga",  [KANA_GI] = "gi",  [KANA_GU] = "gu",
    [KANA_GE] = "ge",  [KANA_GO] = "go",
    [KANA_ZA] = "za",  [KANA_ZI] = "zi",  [KANA_ZU] = "zu",
    [KANA_ZE] = "ze",  [KANA_ZO] = "zo",
    [KANA_DA] = "da",  [KANA_DI] = "di",  [KANA_DU] = "du",
    [KANA_DE] = "de",  [KANA_DO] = "do",
    [KANA_BA] = "ba",  [KANA_BI] = "bi",  [KANA_BU] = "bu",
    [KANA_BE] = "be",  [KANA_BO] = "bo",
    [KANA_VU] = "vu",
    /* Handakuten (semi-voiced) */
    [KANA_PA] = "pa",  [KANA_PI] = "pi",  [KANA_PU] = "pu",
    [KANA_PE] = "pe",  [KANA_PO] = "po",
    /* Small kana */
    [KANA_SMALL_A]  = "xa",  [KANA_SMALL_I]  = "xi",
    [KANA_SMALL_U]  = "xu",  [KANA_SMALL_E]  = "xe",
    [KANA_SMALL_O]  = "xo",
    [KANA_SMALL_YA] = "xya", [KANA_SMALL_YU] = "xyu",
    [KANA_SMALL_YO] = "xyo", [KANA_SMALL_TU] = "xtu",
    /* Punctuation — sent as ASCII, IME converts to fullwidth.
     * 。/．→ ".", 、/，→ "," — actual character depends on IME punctuation style. */
    [KANA_KUTEN]    = ".",   [KANA_TOUTEN]   = ",",
    [KANA_COMMA]    = ",",   [KANA_PERIOD]   = ".",
    [KANA_NAKAGURO] = "/",   [KANA_CHOUON]   = "-",
    /* Digits */
    [KEY_0] = "0", [KEY_1] = "1", [KEY_2] = "2", [KEY_3] = "3", [KEY_4] = "4",
    [KEY_5] = "5", [KEY_6] = "6", [KEY_7] = "7", [KEY_8] = "8", [KEY_9] = "9",
    /* ASCII symbols */
    [KEY_SPACE]    = " ",  [KEY_EXCL]     = "!", [KEY_DQUOTE]   = "\"",
    [KEY_HASH]     = "#",  [KEY_DOLLAR]   = "$", [KEY_PERCENT]  = "%",
    [KEY_AMP]      = "&",  [KEY_SQUOTE]   = "'", [KEY_LPAREN]   = "(",
    [KEY_RPAREN]   = ")",  [KEY_ASTER]    = "*", [KEY_PLUS]     = "+",
    [KEY_COMMA]    = ",",  [KEY_MINUS]    = "-", [KEY_DOT]      = ".",
    [KEY_SLASH]    = "/",  [KEY_COLON]    = ":", [KEY_SEMI]     = ";",
    [KEY_LT]       = "<",  [KEY_EQ]       = "=", [KEY_GT]       = ">",
    [KEY_QUESTION] = "?",  [KEY_AT]       = "@", [KEY_LBKT]     = "[",
    [KEY_BSLH]     = "\\", [KEY_RBKT]     = "]", [KEY_CARET]    = "^",
    [KEY_UNDER]    = "_",  [KEY_GRAVE]    = "`", [KEY_LBRACE]   = "{",
    [KEY_PIPE]     = "|",  [KEY_RBRACE]   = "}", [KEY_TILDE]    = "~",
    /* Yōon (拗音) */
    [KANA_KYA] = "kya", [KANA_KYU] = "kyu", [KANA_KYO] = "kyo",
    [KANA_SYA] = "sya", [KANA_SYU] = "syu", [KANA_SYO] = "syo",
    [KANA_TYA] = "tya", [KANA_TYU] = "tyu", [KANA_TYO] = "tyo",
    [KANA_NYA] = "nya", [KANA_NYU] = "nyu", [KANA_NYO] = "nyo",
    [KANA_HYA] = "hya", [KANA_HYU] = "hyu", [KANA_HYO] = "hyo",
    [KANA_MYA] = "mya", [KANA_MYU] = "myu", [KANA_MYO] = "myo",
    [KANA_RYA] = "rya", [KANA_RYU] = "ryu", [KANA_RYO] = "ryo",
    [KANA_GYA] = "gya", [KANA_GYU] = "gyu", [KANA_GYO] = "gyo",
    [KANA_ZYA] = "zya", [KANA_ZYU] = "zyu", [KANA_ZYO] = "zyo",
    [KANA_DYA] = "dya", [KANA_DYU] = "dyu", [KANA_DYO] = "dyo",
    [KANA_BYA] = "bya", [KANA_BYU] = "byu", [KANA_BYO] = "byo",
    [KANA_PYA] = "pya", [KANA_PYU] = "pyu", [KANA_PYO] = "pyo",
    /* Extended kana (外来音) */
    [KANA_FA]  = "fa",  [KANA_FI]  = "fi",  [KANA_FE]  = "fe",
    [KANA_FO]  = "fo",
    [KANA_TI2] = "thi", [KANA_DI2] = "dhi",
    [KANA_TU2] = "toxu", [KANA_DU2] = "doxu",
    [KANA_WI]  = "uxi",  [KANA_WE]  = "uxe",  [KANA_WO2] = "uxo",
    [KANA_SYE] = "sye", [KANA_ZYE] = "zye", [KANA_TYE] = "tye",
    [KANA_SMALL_WA] = "xwa",
    [KANA_VA] = "va", [KANA_VI] = "vi", [KANA_VE] = "ve", [KANA_VO] = "vo",
    [KANA_VYU] = "vuxyu",
    [KANA_TYU2] = "thu", [KANA_DYU2] = "dhu", [KANA_FYU] = "huxyu",
    [KANA_DYE] = "dixe", [KANA_TSA] = "tuxa",
    [KANA_KWA] = "kuxa", [KANA_KWI] = "kuxi", [KANA_KWE] = "kuxe",
    [KANA_KWO] = "kuxo", [KANA_KWA2] = "kuxwa",
    [KANA_GWA] = "guxa", [KANA_GWI] = "guxi", [KANA_GWE] = "guxe",
    [KANA_GWO] = "guxo", [KANA_GWA2] = "guxwa",
};

/*
 * Map ASCII character to HID encoded keycode (US QWERTY layout).
 * Shifted characters use LS() to add implicit Shift modifier.
 */

#define HID_KEY(usage) ZMK_HID_USAGE(HID_USAGE_KEY, usage)
#define HID_KEY_S(usage) LS(HID_KEY(usage))  /* shifted */

static uint32_t char_to_hid(char c) {
    if (c >= 'a' && c <= 'z') {
        return HID_KEY(((c - 'a') + HID_USAGE_KEY_KEYBOARD_A));
    }
    if (c >= '1' && c <= '9') {
        return HID_KEY(((c - '1') + HID_USAGE_KEY_KEYBOARD_1_AND_EXCLAMATION));
    }
    switch (c) {
    /* Unshifted keys */
    case '0': return HID_KEY(HID_USAGE_KEY_KEYBOARD_0_AND_RIGHT_PARENTHESIS);
    case ' ': return HID_KEY(HID_USAGE_KEY_KEYBOARD_SPACEBAR);
    case '-': return HID_KEY(HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE);
    case '=': return HID_KEY(HID_USAGE_KEY_KEYBOARD_EQUAL_AND_PLUS);
    case '[': return HID_KEY(HID_USAGE_KEY_KEYBOARD_LEFT_BRACKET_AND_LEFT_BRACE);
    case ']': return HID_KEY(HID_USAGE_KEY_KEYBOARD_RIGHT_BRACKET_AND_RIGHT_BRACE);
    case '\\': return HID_KEY(HID_USAGE_KEY_KEYBOARD_BACKSLASH_AND_PIPE);
    case ';': return HID_KEY(HID_USAGE_KEY_KEYBOARD_SEMICOLON_AND_COLON);
    case '\'': return HID_KEY(HID_USAGE_KEY_KEYBOARD_APOSTROPHE_AND_QUOTE);
    case '`': return HID_KEY(HID_USAGE_KEY_KEYBOARD_GRAVE_ACCENT_AND_TILDE);
    case ',': return HID_KEY(HID_USAGE_KEY_KEYBOARD_COMMA_AND_LESS_THAN);
    case '.': return HID_KEY(HID_USAGE_KEY_KEYBOARD_PERIOD_AND_GREATER_THAN);
    case '/': return HID_KEY(HID_USAGE_KEY_KEYBOARD_SLASH_AND_QUESTION_MARK);
    /* Shifted keys */
    case '!': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_1_AND_EXCLAMATION);
    case '@': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_2_AND_AT);
    case '#': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_3_AND_HASH);
    case '$': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_4_AND_DOLLAR);
    case '%': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_5_AND_PERCENT);
    case '^': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_6_AND_CARET);
    case '&': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_7_AND_AMPERSAND);
    case '*': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_8_AND_ASTERISK);
    case '(': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_9_AND_LEFT_PARENTHESIS);
    case ')': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_0_AND_RIGHT_PARENTHESIS);
    case '_': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE);
    case '+': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_EQUAL_AND_PLUS);
    case '{': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_LEFT_BRACKET_AND_LEFT_BRACE);
    case '}': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_RIGHT_BRACKET_AND_RIGHT_BRACE);
    case '|': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_BACKSLASH_AND_PIPE);
    case ':': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_SEMICOLON_AND_COLON);
    case '"': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_APOSTROPHE_AND_QUOTE);
    case '~': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_GRAVE_ACCENT_AND_TILDE);
    case '<': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_COMMA_AND_LESS_THAN);
    case '>': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_PERIOD_AND_GREATER_THAN);
    case '?': return HID_KEY_S(HID_USAGE_KEY_KEYBOARD_SLASH_AND_QUESTION_MARK);
    default:  return 0;
    }
}

/* ── Kana output ──────────────────────────────────────────── */

static void output_kana_unlocked(uint32_t kana_id, int64_t timestamp) {
    if (kana_id == KANA_NONE) {
        return;
    }

    /* CDIS_KEY path intentionally runs before KANA_COUNT validation. */
    if (kana_id >= CDIS_RAW_KEYCODE_THRESHOLD) {
        LOG_DBG("output_kana raw keycode 0x%08x", kana_id);
        raise_zmk_keycode_state_changed_from_encoded(kana_id, true, timestamp);
        raise_zmk_keycode_state_changed_from_encoded(kana_id, false, timestamp);
        return;
    }

    if (kana_id >= KANA_COUNT) {
        return;
    }

    const char *romaji = romaji_table[kana_id];
    if (!romaji) {
        return;
    }

    for (const char *p = romaji; *p; p++) {
        uint32_t encoded = char_to_hid(*p);
        if (encoded) {
            raise_zmk_keycode_state_changed_from_encoded(encoded, true, timestamp);
            raise_zmk_keycode_state_changed_from_encoded(encoded, false, timestamp);
        }
    }

    LOG_DBG("output_kana id=%d romaji=\"%s\"", kana_id, romaji);
}

static void output_kana(uint32_t kana_id, int64_t timestamp) {
    if (kana_id == KANA_NONE) {
        return;
    }
    struct chordis_action act = {
        .u.key = { .timestamp = timestamp, .code = kana_id },
        .kind = CHORDIS_ACT_KANA,
    };
    push_action_locked(&act);
}

static void output_combo_result(uint32_t result, uint32_t position,
                                int64_t pressed_ts, int64_t invoke_ts) {
    if (result == KANA_NONE) {
        return;
    }
    if (is_combo_binding_result(result)) {
        uint32_t idx = result - CHORDIS_COMBO_BINDING_BASE;
        if (idx >= combo_binding_count) {
            LOG_ERR("combo binding index out of range: %u", idx);
            return;
        }
        zmk_keymap_layer_id_t layer =
            chordis_active_layer > 0
                ? (zmk_keymap_layer_id_t)chordis_active_layer
                : zmk_keymap_layer_default();
        struct chordis_action act = {
            .u.tap = {
                .event = {
                    .position = position,
                    .timestamp = invoke_ts,
                    .layer = layer,
                },
                .binding = combo_bindings[idx],
            },
            .kind = CHORDIS_ACT_BINDING_TAP,
        };
        push_action_locked(&act);
        return;
    }
    output_kana(result, pressed_ts);
}

/* Public API — usable from &cdis_kana behavior */
void chordis_output_kana(uint32_t kana_code, int64_t timestamp) {
    output_kana_unlocked(kana_code, timestamp);
}

static void output_shifted_kana(const uint32_t kana[CHORDIS_KANA_SLOTS],
                                enum chordis_thumb_side side,
                                int64_t timestamp) {
    int idx = side + 1; /* shift 0 → kana[1], shift 1 → kana[2], etc. */
    LOG_DBG("output_shifted side=%d idx=%d kana=0x%04x", side, idx, kana[idx]);
    output_kana(kana[idx], timestamp);
}

static void output_thumb_tap_for(const struct zmk_behavior_binding *tap,
                                 struct zmk_behavior_binding_event press_ev,
                                 uint32_t position, int64_t pressed_ts,
                                 int64_t timestamp) {
    LOG_DBG("output_thumb_tap binding=%s param1=0x%08x pos=%u",
            tap->behavior_dev, tap->param1, position);

    if (position != CHORDIS_NO_POSITION) {
        record_last_tapped_pos_locked(position, pressed_ts);
    }
    press_ev.timestamp = timestamp;
    enqueue_binding_tap_locked(tap, press_ev);
}

static void output_thumb_tap_slot(int slot, int64_t timestamp) {
    if (slot < 0 || slot >= CHORDIS_MAX_TRACKERS) {
        return;
    }
    output_thumb_tap_for(&sm.thumb_slots[slot].tap_binding,
                         sm.thumb_slots[slot].press_event,
                         sm.thumb_slots[slot].position,
                         sm.thumb_slots[slot].pressed_ts,
                         timestamp);
}

/* ── Deferred mode-off & host-sync layer coordination ────── */

static uint32_t resolve_auto_off_keycode_locked(void) {
    if (auto_off_ime_keycode_explicit) {
        return auto_off_ime_keycode;
    }
    const struct chordis_input_source *src0 = chordis_source_find(0);
    if (src0 != NULL) {
        return src0->keycode;
    }
    return auto_off_ime_keycode;
}

static int try_complete_pending_off_locked(int64_t timestamp,
                                           bool *notify_auto_off_out) {
    if (notify_auto_off_out != NULL) {
        *notify_auto_off_out = false;
    }
    if (chordis_pending_off_cause == CHORDIS_PENDING_OFF_NONE ||
        zmk_hid_get_explicit_mods() != 0 ||
        is_hold_active_locked() ||
        chordis_binding_release_pending()) {
        return -1;
    }

    int layer = chordis_pending_off_layer;
    int next_layer = chordis_pending_next_layer;
    enum chordis_pending_off_cause cause = chordis_pending_off_cause;

    if (cause == CHORDIS_PENDING_OFF_HOST_SYNC) {
        if (chordis_is_pt_word_active()) {
            LOG_DBG("deferred host-sync transition skipped: pt_word active");
            clear_pending_off_locked();
            return -1;
        }
        if (chordis_engine_cancel_locked() < 0) {
            return -1;
        }
        clear_pending_off_locked();
        int off_layer = chordis_active_layer > 0 ? chordis_active_layer : layer;
        if (off_layer > 0 &&
            zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)off_layer) >= 0) {
            chordis_active_layer = -1;
            apply_layout_for_layer_locked(-1);
            if (next_layer > 0 &&
                zmk_keymap_layer_activate((zmk_keymap_layer_id_t)next_layer) >= 0) {
                chordis_active_layer = next_layer;
                apply_layout_for_layer_locked(next_layer);
                return next_layer;
            }
            return 0;
        }
        return -1;
    }

    if (cause == CHORDIS_PENDING_OFF_AUTO_OFF) {
        /* Re-check the currently active source layer so an AUTO_OFF armed
         * while layer-suppressed (layer == 0) still deactivates any layer that
         * became active before modifier release. */
        int off_layer = chordis_active_layer > 0 ? chordis_active_layer : layer;
        uint32_t ime_kc = resolve_auto_off_keycode_locked();
        LOG_DBG("deferred auto-off: deactivate layer=%d + kc=0x%08x", off_layer, ime_kc);
        chordis_pt_word_deactivate_silent();
        if (off_layer > 0) {
            if (chordis_engine_flush_locked(timestamp) < 0) {
                LOG_ERR("deferred auto-off postponed while hold release is pending");
                return -1;
            }
            clear_pending_off_locked();
            if (zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)off_layer) >= 0) {
                chordis_active_layer = -1;
                apply_layout_for_layer_locked(-1);
                chordis_host_ime_on = false;
                chordis_set_current_source_id(0);
                enqueue_raw_keycode_tap_locked(ime_kc, timestamp);
                if (notify_auto_off_out != NULL) {
                    *notify_auto_off_out = true;
                }
                return 0;
            }
            return -1;
        }

        /* Default-layer IME-only auto-off (off_layer == 0): no source layer
         * to deactivate; emit configured keycode and clear logical source state. */
        clear_pending_off_locked();
        chordis_host_ime_on = false;
        chordis_set_current_source_id(0);
        enqueue_raw_keycode_tap_locked(ime_kc, timestamp);
        if (notify_auto_off_out != NULL) {
            *notify_auto_off_out = true;
        }
        return -1;
    }

    clear_pending_off_locked();
    return -1;
}

static void chordis_pending_off_work_handler(struct k_work *work) {
    (void)work;
    bool notify_auto_off = false;
    ENGINE_LOCK();
    int target_layer = try_complete_pending_off_locked(chordis_pending_off_timestamp,
                                                       &notify_auto_off);
    engine_unlock_and_dispatch();
    if (notify_auto_off) {
        chordis_notify_local_source_change(0);
    } else if (target_layer >= 0) {
        chordis_state_publish();
    }
}

int chordis_engine_complete_pending_off_if_ready(int64_t timestamp) {
    bool notify_auto_off = false;
    ENGINE_LOCK();
    int target_layer = try_complete_pending_off_locked(timestamp, &notify_auto_off);
    engine_unlock_and_dispatch();
    if (notify_auto_off) {
        chordis_notify_local_source_change(0);
    } else if (target_layer >= 0) {
        chordis_state_publish();
    }
    return target_layer;
}

int chordis_engine_sync_switch_layer(int target_layer, int64_t timestamp) {
    int normalized = target_layer > 0 ? target_layer : 0;

    ENGINE_LOCK();
    chordis_engine_init_locked();

    /* Already on target layer (including both default layer). */
    if ((normalized == 0 && chordis_active_layer <= 0) ||
        (normalized > 0 && chordis_active_layer == normalized)) {
        if (chordis_pending_off_cause == CHORDIS_PENDING_OFF_HOST_SYNC) {
            clear_pending_off_locked();
        }
        ENGINE_UNLOCK();
        return 0;
    }

    /* Leaving an active non-default layer (to default or to another layer). */
    if (chordis_active_layer > 0) {
        if (chordis_is_pt_word_active()) {
            LOG_DBG("host-sync layer switch ignored while pt_word active");
            ENGINE_UNLOCK();
            return 0;
        }

        if (zmk_hid_get_explicit_mods() != 0 ||
            is_hold_active_locked() ||
            chordis_binding_release_pending()) {
            /* Never downgrade an armed AUTO_OFF to HOST_SYNC. */
            if (chordis_pending_off_cause != CHORDIS_PENDING_OFF_AUTO_OFF) {
                chordis_pending_off_layer = chordis_active_layer;
                chordis_pending_next_layer = normalized;
                chordis_pending_off_cause = CHORDIS_PENDING_OFF_HOST_SYNC;
                schedule_pending_off_locked(timestamp);
            }
            ENGINE_UNLOCK();
            return 0;
        }

        int cancel_ret = chordis_engine_cancel_locked();
        if (cancel_ret < 0) {
            if (chordis_pending_off_cause != CHORDIS_PENDING_OFF_AUTO_OFF) {
                chordis_pending_off_layer = chordis_active_layer;
                chordis_pending_next_layer = normalized;
                chordis_pending_off_cause = CHORDIS_PENDING_OFF_HOST_SYNC;
                schedule_pending_off_locked(timestamp);
            }
            ENGINE_UNLOCK();
            return cancel_ret;
        }

        if (chordis_pending_off_cause == CHORDIS_PENDING_OFF_HOST_SYNC) {
            clear_pending_off_locked();
        }

        int ret = zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)chordis_active_layer);
        if (ret < 0) {
            ENGINE_UNLOCK();
            return ret;
        }
        chordis_active_layer = -1;
        apply_layout_for_layer_locked(-1);

        if (normalized > 0) {
            ret = zmk_keymap_layer_activate((zmk_keymap_layer_id_t)normalized);
            if (ret >= 0) {
                chordis_active_layer = normalized;
                apply_layout_for_layer_locked(normalized);
            }
        }
        ENGINE_UNLOCK();
        return ret;
    }

    /* Currently on default layer; activating a non-default target layer. */
    if (chordis_pending_off_cause == CHORDIS_PENDING_OFF_HOST_SYNC) {
        clear_pending_off_locked();
    }
    int ret = zmk_keymap_layer_activate((zmk_keymap_layer_id_t)normalized);
    if (ret >= 0) {
        chordis_active_layer = normalized;
        apply_layout_for_layer_locked(normalized);
    }
    ENGINE_UNLOCK();
    return ret;
}

#ifdef CHORDIS_HOST_TEST
void chordis_engine_arm_auto_off_for_test(int layer, int64_t timestamp) {
    ENGINE_LOCK();
    chordis_pending_off_layer = layer;
    chordis_pending_next_layer = 0;
    chordis_pending_off_cause = CHORDIS_PENDING_OFF_AUTO_OFF;
    schedule_pending_off_locked(timestamp);
    ENGINE_UNLOCK();
    chordis_state_publish();
}

void chordis_engine_set_combo_timeout_for_test(uint32_t combo_timeout_ms) {
    ENGINE_LOCK();
    global_timing.combo_timeout_ms = combo_timeout_ms;
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            test_layouts[i].timing.combo_timeout_ms = combo_timeout_ms;
        }
    }
    ENGINE_UNLOCK();
}

void chordis_engine_set_combo_rollover_for_test(
    uint32_t combo_max_gap_ms,
    uint32_t combo_sequential_ratio_threshold,
    uint32_t combo_sequential_min_overlap_ms) {
    ENGINE_LOCK();
    global_timing.combo_max_gap_ms = combo_max_gap_ms;
    global_timing.combo_sequential_ratio_threshold = combo_sequential_ratio_threshold;
    global_timing.combo_sequential_min_overlap_ms = combo_sequential_min_overlap_ms;
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            test_layouts[i].timing.combo_max_gap_ms = combo_max_gap_ms;
            test_layouts[i].timing.combo_sequential_ratio_threshold =
                combo_sequential_ratio_threshold;
            test_layouts[i].timing.combo_sequential_min_overlap_ms =
                combo_sequential_min_overlap_ms;
        }
    }
    ENGINE_UNLOCK();
}

void chordis_engine_set_auto_off_ime_keycode_for_test(uint32_t keycode) {
    ENGINE_LOCK();
    auto_off_ime_keycode = keycode;
    auto_off_ime_keycode_explicit = true;
    ENGINE_UNLOCK();
}

void chordis_engine_set_default_combo_match_mode_for_test(
    enum chordis_combo_match_mode mode) {
    ENGINE_LOCK();
    global_timing.default_combo_match_mode = mode;
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            test_layouts[i].timing.default_combo_match_mode = mode;
        }
    }
    invalidate_combo_index_locked();
    ENGINE_UNLOCK();
}

void chordis_engine_set_combo_commit_mode_for_test(
    enum chordis_combo_commit_mode mode) {
    ENGINE_LOCK();
    global_timing.combo_commit_mode = mode;
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            test_layouts[i].timing.combo_commit_mode = mode;
        }
    }
    ENGINE_UNLOCK();
}

void chordis_engine_set_thumb_shift_mode_for_test(
    enum chordis_thumb_shift_mode mode) {
    ENGINE_LOCK();
    global_timing.thumb_shift_mode = mode;
    if (layout_table != NULL && layout_count > 0) {
        ensure_dyn_layout_storage_locked();
        for (size_t i = 0; i < layout_count; i++) {
            test_layouts[i].timing.thumb_shift_mode = mode;
        }
    }
    ENGINE_UNLOCK();
}

void chordis_engine_set_layouts_for_test(const struct chordis_layout_config *layouts,
                                         size_t count) {
    ENGINE_LOCK();
    if (layouts == NULL || count == 0) {
        layout_table = NULL;
        layout_count = 0;
        active_layout_idx = -1;
        active_combo_set_mask = (1u << 0);
        invalidate_combo_index_locked();
        ENGINE_UNLOCK();
        return;
    }
    if (count > (size_t)CHORDIS_MAX_LAYOUTS) {
        count = (size_t)CHORDIS_MAX_LAYOUTS;
    }
    memcpy(test_layouts, layouts, count * sizeof(test_layouts[0]));
    for (size_t i = 0; i < count; i++) {
        if (layouts[i].combo_set_order != NULL && layouts[i].combo_set_count > 0u) {
            uint8_t n = layouts[i].combo_set_count;
            if (n > CHORDIS_MAX_COMBO_SETS) {
                n = CHORDIS_MAX_COMBO_SETS;
            }
            memcpy(test_layout_cset_orders[i], layouts[i].combo_set_order, n);
            test_layouts[i].combo_set_order = test_layout_cset_orders[i];
            test_layouts[i].combo_set_count = n;
            test_layouts[i].combo_set_mask = layout_combo_set_mask(&test_layouts[i]);
        } else {
            test_layouts[i].combo_set_order = NULL;
            test_layouts[i].combo_set_count = 0u;
        }
    }
    layout_table = test_layouts;
    layout_count = count;
    apply_layout_for_layer_locked(chordis_active_layer);
    invalidate_combo_index_locked();
    ENGINE_UNLOCK();
}

struct chordis_timing_config chordis_engine_get_global_timing_for_test(void) {
    ENGINE_LOCK();
    struct chordis_timing_config copy = global_timing;
    ENGINE_UNLOCK();
    return copy;
}

void chordis_engine_reset_test_state(void) {
    ENGINE_LOCK();
    last_tapped.position = INT32_MIN;
    last_tapped.timestamp = 0;
    last_tapped.valid = false;
    undecided_ht = NULL;
    ht_clear_captured_locked();
    global_timing.timeout_ms = 100;
    global_timing.combo_timeout_ms = 300;
    global_timing.combo_max_gap_ms = 0;
    global_timing.combo_sequential_ratio_threshold = 1;
    global_timing.combo_sequential_min_overlap_ms = 20;
    global_timing.sequential_ratio_threshold = 2;
    global_timing.sequential_min_overlap_ms = 20;
    global_timing.thumb_shift_mode = CHORDIS_THUMB_SHIFT_CONTINUOUS;
    global_timing.thumb_watchdog_ms = 5000;
    global_timing.default_combo_match_mode = CHORDIS_COMBO_MATCH_ANY_FACE;
    global_timing.combo_commit_mode = CHORDIS_COMBO_COMMIT_ON_RELEASE;
    global_timing.default_ht_flavor = CHORDIS_HT_FLAVOR_BALANCED;
    global_timing.default_hold_trigger_on_release = false;
    global_timing.default_tapping_term_ms = 200;
    global_timing.default_quick_tap_ms = 0;
    global_timing.default_require_prior_idle_ms = 0;
    global_timing.hold_after_partner_release_ms = 30;
    auto_off_ime_keycode = LANG2;
    auto_off_ime_keycode_explicit = false;
    layout_table = static_layout_table;
    layout_count = static_layout_count;
    active_layout_idx = -1;
    active_combo_set_mask = (layout_count == 0) ? (1u << 0) : 0u;
    apply_layout_for_layer_locked(chordis_active_layer);
    invalidate_combo_index_locked();
    combo_index_rebuild_count = 0;
    ENGINE_UNLOCK();
}

uint32_t chordis_engine_get_combo_index_rebuild_count_for_test(void) {
    ENGINE_LOCK();
    uint32_t count = combo_index_rebuild_count;
    ENGINE_UNLOCK();
    return count;
}
#endif

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)

static bool chordis_is_modifier_keycode(uint16_t usage_page, uint32_t keycode) {
    return usage_page == HID_USAGE_KEY &&
           keycode >= HID_USAGE_KEY_KEYBOARD_LEFTCONTROL &&
           keycode <= HID_USAGE_KEY_KEYBOARD_RIGHT_GUI;
}

static int chordis_keycode_listener_locked(const zmk_event_t *eh, bool *publish_state_out) {
    const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (ev == NULL) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    if (ev->state && !chordis_is_modifier_keycode(ev->usage_page, ev->keycode)) {
        record_last_tapped_keycode_locked(ev->timestamp);
    }

    /* Run dismissal after the current keycode event has finished bubbling.
     * zmk_hid_get_explicit_mods() is updated by ZMK's HID listener, whose
     * relative linker-section order is not part of the event API contract. */
    if (!ev->state && chordis_pending_off_cause != CHORDIS_PENDING_OFF_NONE) {
        schedule_pending_off_locked(ev->timestamp);
        return ZMK_EV_EVENT_BUBBLE;
    }

#ifdef CHORDIS_AUTO_OFF_ENABLED
    if ((chordis_active_layer < 0 && !chordis_host_ime_on) || !ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    uint8_t mods = zmk_hid_get_explicit_mods();
    if (mods == 0) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    for (size_t i = 0; i < AUTO_OFF_PAIR_COUNT; i++) {
        uint32_t cfg_mod_mask = auto_off_keys[i * 2];
        uint32_t cfg_encoded = auto_off_keys[i * 2 + 1];
        uint16_t cfg_page = (cfg_encoded >> 16) & 0xFFFF;
        uint32_t cfg_keycode = cfg_encoded & 0xFFFF;

        if ((mods & cfg_mod_mask) &&
            ev->usage_page == cfg_page &&
            ev->keycode == cfg_keycode) {
            int armed_layer = chordis_active_layer >= 0 ? chordis_active_layer : 0;
            LOG_DBG("auto-off armed: mods=0x%02x key=0x%04x layer=%d (deferred)",
                    mods, ev->keycode, armed_layer);

            chordis_pending_off_layer = armed_layer;
            chordis_pending_off_cause = CHORDIS_PENDING_OFF_AUTO_OFF;
            *publish_state_out = true;
            return ZMK_EV_EVENT_BUBBLE;
        }
    }
#else
    (void)publish_state_out;
#endif /* CHORDIS_AUTO_OFF_ENABLED */

    return ZMK_EV_EVENT_BUBBLE;
}

static int chordis_keycode_listener(const zmk_event_t *eh) {
    bool publish_state = false;
    ENGINE_LOCK();
    int ret = chordis_keycode_listener_locked(eh, &publish_state);
    ENGINE_UNLOCK();
    if (publish_state) {
        chordis_state_publish();
    }
    return ret;
}

ZMK_LISTENER(chordis_auto_off, chordis_keycode_listener);
ZMK_SUBSCRIPTION(chordis_auto_off, zmk_keycode_state_changed);

#endif /* !CHORDIS_HOST_TEST */
