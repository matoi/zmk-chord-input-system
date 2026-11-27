/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA character key behavior.
 * Each instance holds up to 5 kana codes (unshifted + up to 4 shift layers)
 * and delegates to the shared NICOLA engine on press/release.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input

#include <string.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

/*
 * Modifier passthrough always invokes the binding at the same physical
 * position on the default layer. Returning TRANSPARENT is insufficient when
 * this behavior was invoked by another behavior (rather than by the keymap
 * layer walk), and binding->param1 does not identify the call path.
 */

/* Per-position state for modifier passthrough */
enum passthrough_mode {
    PT_NONE,       /* normal NICOLA processing */
    PT_BASE,       /* default-layer binding was invoked directly */
    PT_SUPPRESSED, /* passthrough press failed; consume the matching release */
};

#include <zmk/matrix.h>

static uint8_t passthrough_state[ZMK_KEYMAP_LEN];

struct behavior_cdis_config {
    uint32_t kana[CHORDIS_KANA_SLOTS]; /* [unshifted, shift0, shift1, ...] */
    uint32_t kana_count;               /* actual number of elements from DT */
    bool                       has_hold;
    struct chordis_hold_config  hold;   /* valid when has_hold == true */
    /* hold-required-key-positions (Slice G). Flexible array member trailing
     * the struct, mirroring ZMK's behavior_hold_tap_config layout. */
    uint32_t                   hold_required_positions_len;
    int32_t                    hold_required_positions[];
};

static int cdis_binding_pressed(struct zmk_behavior_binding *binding,
                                  struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(passthrough_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    if (chordis_binding_release_pending()) {
        LOG_ERR("press suppressed while binding release is pending: pos=%d", pos);
        passthrough_state[pos] = PT_SUPPRESSED;
        return ZMK_BEHAVIOR_OPAQUE;
    }

    /* Complete any ready deferred OFF synchronously so the first key pressed
     * right after modifier release runs on the default layer without waiting
     * for the workqueue. */
    bool sync_off_completed =
        chordis_engine_complete_pending_off_if_ready(event.timestamp);

    /* Passthrough triggers:
     *   1. external modifier held (existing shortcut path)
     *   2. NICOLA-driven hold action active (e.g. char-key hold-tap →
     *      &kp LSHFT). The engine knows authoritatively whether any
     *      tracker resolved to TRK_HOLD; we trust that over the HID
     *      modifier state to also cover non-modifier hold bindings.
     *   3. deferred mode-off just deactivated the Chord Input layer. */
    if (sync_off_completed || chordis_should_passthrough()) {
        const struct zmk_behavior_binding *base =
            zmk_keymap_get_layer_binding_at_idx(zmk_keymap_layer_default(), pos);
        if (base == NULL || base->behavior_dev == NULL ||
            strcmp(base->behavior_dev, binding->behavior_dev) == 0) {
            LOG_ERR("passthrough: missing or recursive default-layer binding at pos=%d", pos);
            passthrough_state[pos] = PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }

        struct zmk_behavior_binding base_copy = *base;
        if (!chordis_pt_binding_store(CHORDIS_PT_OWNER_CHAR, pos, &base_copy)) {
            LOG_ERR("passthrough: active binding table full at pos=%d", pos);
            passthrough_state[pos] = PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding_event base_event = event;
        base_event.layer = zmk_keymap_layer_default();
        LOG_DBG("passthrough: invoke default-layer binding %s pos=%d mods=0x%02x",
                base_copy.behavior_dev, pos,
                zmk_hid_get_explicit_mods());
        int ret = zmk_behavior_invoke_binding(&base_copy, base_event, true);
        if (ret < 0) {
            chordis_pt_binding_take(CHORDIS_PT_OWNER_CHAR, pos, NULL);
            LOG_ERR("passthrough: default-layer press failed pos=%d err=%d", pos, ret);
            passthrough_state[pos] = PT_SUPPRESSED;
            return ret;
        }

        passthrough_state[pos] = PT_BASE;
        return ZMK_BEHAVIOR_OPAQUE;
    }

    passthrough_state[pos] = PT_NONE;

    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_config *cfg = dev->config;

    if (cfg->has_hold) {
        /* Build a local hold config so the engine sees the hrkp pointer
         * (which references the flex array tail of cfg). */
        struct chordis_hold_config hold = cfg->hold;
        hold.hold_required_positions       = cfg->hold_required_positions_len > 0
                                                ? cfg->hold_required_positions
                                                : NULL;
        hold.hold_required_positions_count = cfg->hold_required_positions_len;
        chordis_on_char_pressed(cfg->kana, event, &hold);
    } else {
        chordis_on_char_pressed(cfg->kana, event, NULL);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_binding_released(struct zmk_behavior_binding *binding,
                                   struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(passthrough_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    enum passthrough_mode mode = passthrough_state[pos];

    passthrough_state[pos] = PT_NONE;

    switch (mode) {
    case PT_BASE: {
        struct zmk_behavior_binding base;
        if (!chordis_pt_binding_take(CHORDIS_PT_OWNER_CHAR, pos, &base)) {
            LOG_ERR("passthrough: missing stored binding on release pos=%d", pos);
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding_event base_event = event;
        base_event.layer = zmk_keymap_layer_default();
        LOG_DBG("passthrough: release default-layer binding %s pos=%d",
                base.behavior_dev, pos);
        int ret = chordis_binding_release_or_defer(&base, base_event);
        return ret < 0 ? ret : ZMK_BEHAVIOR_OPAQUE;
    }

    case PT_SUPPRESSED:
        return ZMK_BEHAVIOR_OPAQUE;

    default:
        chordis_on_char_released(event);
        return ZMK_BEHAVIOR_OPAQUE;
    }
}

static const struct behavior_driver_api behavior_cdis_driver_api = {
    .binding_pressed = cdis_binding_pressed,
    .binding_released = cdis_binding_released,
};

/*
 * Pad the DT kana array to CHORDIS_KANA_SLOTS with KANA_NONE.
 * DT may provide 3 elements (legacy NICOLA) or up to 5 (with extra shifts).
 */
#define _NC_KANA_PAD_1(n, i) \
    COND_CODE_1(DT_INST_PROP_HAS_IDX(n, kana, i), (DT_INST_PROP_BY_IDX(n, kana, i)), (KANA_NONE))

/* Hold-tap config helpers — guarded by COND_CODE_1 so unused arms don't
 * reference missing DT properties (which would be a build error). */
#define _NC_HOLD_DEV(n) \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, hold_behavior), \
        (DEVICE_DT_NAME(DT_INST_PHANDLE(n, hold_behavior))), (NULL))

#define _NC_HOLD_PARAM(n) \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, hold_param), \
        (DT_INST_PROP(n, hold_param)), (0))

#define _NC_ASSERT_TIMING_RANGE(n, prop)                                                          \
    BUILD_ASSERT(DT_INST_PROP_OR(n, prop, 0) >= 0 &&                                             \
                     DT_INST_PROP_OR(n, prop, 0) <= 60000,                                       \
                 #prop " must be in the range 0-60000")

#define NC_INST(n)                                                                                 \
    BUILD_ASSERT(DT_INST_PROP_LEN(n, kana) >= 3 && DT_INST_PROP_LEN(n, kana) <= 5,                \
                 "chord-input kana must contain between 3 and 5 entries");                        \
    BUILD_ASSERT(!DT_INST_NODE_HAS_PROP(n, hold_behavior) ||                                      \
                     DT_INST_NODE_HAS_PROP(n, hold_param),                                         \
                 "hold-param is required when hold-behavior is set");                             \
    _NC_ASSERT_TIMING_RANGE(n, tapping_term_ms);                                                   \
    _NC_ASSERT_TIMING_RANGE(n, quick_tap_ms);                                                      \
    _NC_ASSERT_TIMING_RANGE(n, require_prior_idle_ms);                                             \
    _NC_ASSERT_TIMING_RANGE(n, hold_after_partner_release_ms);                                     \
    static const struct behavior_cdis_config behavior_cdis_config_##n = {                       \
        .kana = { _NC_KANA_PAD_1(n, 0), _NC_KANA_PAD_1(n, 1), _NC_KANA_PAD_1(n, 2),             \
                  _NC_KANA_PAD_1(n, 3), _NC_KANA_PAD_1(n, 4) },                                   \
        .kana_count = DT_INST_PROP_LEN(n, kana),                                                   \
        .has_hold   = DT_INST_NODE_HAS_PROP(n, hold_behavior),                                     \
        .hold = {                                                                                  \
            .binding = { .behavior_dev = _NC_HOLD_DEV(n),                                          \
                         .param1 = _NC_HOLD_PARAM(n) },                                            \
            /* 0 = inherit from cdis_config global (resolved in engine). */                       \
            .tapping_term_ms       = DT_INST_PROP_OR(n, tapping_term_ms, 0),                       \
            .quick_tap_ms          = DT_INST_PROP_OR(n, quick_tap_ms, 0),                          \
            .require_prior_idle_ms = DT_INST_PROP_OR(n, require_prior_idle_ms, 0),                 \
            .hold_after_partner_release_ms = DT_INST_PROP_OR(n, hold_after_partner_release_ms, 0), \
        },                                                                                         \
        .hold_required_positions_len = DT_INST_PROP_LEN(n, hold_required_key_positions),           \
        .hold_required_positions     = DT_INST_PROP(n, hold_required_key_positions),               \
    };                                                                                             \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, NULL, &behavior_cdis_config_##n, POST_KERNEL,         \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &behavior_cdis_driver_api);

DT_INST_FOREACH_STATUS_OKAY(NC_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
