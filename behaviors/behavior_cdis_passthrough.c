/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA passthrough behavior.
 * Wraps an arbitrary binding (e.g. &kp LCTRL, &mo LY_SCRL) and adds
 * modifier-aware passthrough: when passthrough is active, invokes the binding
 * at the same position on the default layer instead.
 *
 * This solves the problem where non-nicola keys on the NICOLA layer
 * (modifiers, layer switches, etc.) block access to default-layer keys
 * when used with hold-tap modifiers.
 *
 * Usage in DTS:
 *   cdis_pt_ctrl: cdis_pt_ctrl {
 *       compatible = "zmk,behavior-chord-input-passthrough";
 *       bindings = <&kp LCTRL>;
 *   };
 *
 * In keymap:
 *   &cdis_pt_ctrl   // inactive -> &kp LCTRL; active -> default-layer binding
 *
 * Limitation: modifier stacking (e.g. Ctrl+Shift where both are on
 * the NICOLA layer) is not possible -- a held modifier causes all
 * passthrough keys to invoke their default-layer bindings.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_passthrough

#include <string.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

struct behavior_cdis_passthrough_config {
    struct zmk_behavior_binding binding;
    bool boundary_only;
};

/* Per-position state to track how press was handled */
enum pt_mode {
    PT_NONE = 0,   /* no press recorded for this position */
    PT_NORMAL,     /* invoked inner binding */
    PT_BASE,       /* invoked the default-layer binding */
    PT_SUPPRESSED, /* passthrough press failed; consume the matching release */
};

static uint8_t pt_state[ZMK_KEYMAP_LEN];

static int cdis_pt_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(pt_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    if (chordis_binding_release_pending()) {
        LOG_ERR("press suppressed while binding release is pending: pos=%d", pos);
        pt_state[pos] = PT_SUPPRESSED;
        return ZMK_BEHAVIOR_OPAQUE;
    }

    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_passthrough_config *cfg = dev->config;

    int completed_layer =
        chordis_engine_complete_pending_off_if_ready(event.timestamp);
    bool should_pt = !cfg->boundary_only && chordis_should_passthrough();

    if (completed_layer >= 0 || should_pt) {
        zmk_keymap_layer_id_t target_layer =
            (completed_layer > 0 && !should_pt)
                ? (zmk_keymap_layer_id_t)completed_layer
                : zmk_keymap_layer_default();
        const struct zmk_behavior_binding *base =
            zmk_keymap_get_layer_binding_at_idx(target_layer, pos);
        if (base == NULL || base->behavior_dev == NULL ||
            strcmp(base->behavior_dev, binding->behavior_dev) == 0) {
            LOG_ERR("passthrough: missing or recursive layer %d binding at pos=%d",
                    target_layer, pos);
            pt_state[pos] = PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }

        struct zmk_behavior_binding base_copy = *base;
        if (!chordis_pt_binding_store(CHORDIS_PT_OWNER_PASSTHROUGH, pos, &base_copy,
                                      (uint8_t)target_layer)) {
            LOG_ERR("passthrough: active binding table full at pos=%d", pos);
            pt_state[pos] = PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding_event base_event = event;
        base_event.layer = target_layer;
        LOG_DBG("passthrough: invoking layer %d binding %s pos=%d",
                target_layer, base_copy.behavior_dev, pos);
        int ret = zmk_behavior_invoke_binding(&base_copy, base_event, true);
        if (ret < 0) {
            chordis_pt_binding_take(CHORDIS_PT_OWNER_PASSTHROUGH, pos, NULL, NULL);
            LOG_ERR("passthrough: layer %d press failed pos=%d err=%d",
                    target_layer, pos, ret);
            pt_state[pos] = PT_SUPPRESSED;
            return ret;
        }

        pt_state[pos] = PT_BASE;
        return ZMK_BEHAVIOR_OPAQUE;
    }

    LOG_DBG("passthrough: invoking inner binding %s pos=%d",
            cfg->binding.behavior_dev, pos);

    /* This key is outside the chord-input grammar. Commit all earlier kana
     * before a modifier/layer binding can change their interpretation. */
    int commit_ret =
        chordis_engine_commit_before_external_binding(event.timestamp);
    if (commit_ret < 0) {
        LOG_ERR("passthrough: commit failed pos=%d err=%d; suppressing press",
                pos, commit_ret);
        pt_state[pos] = PT_SUPPRESSED;
        return commit_ret;
    }
    int ret = zmk_behavior_invoke_binding(&cfg->binding, event, true);
    if (ret < 0) {
        LOG_ERR("passthrough: inner press failed pos=%d err=%d", pos, ret);
        pt_state[pos] = PT_SUPPRESSED;
        return ret;
    }
    pt_state[pos] = PT_NORMAL;
    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_pt_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(pt_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    enum pt_mode mode = pt_state[pos];
    pt_state[pos] = PT_NONE;

    if (mode == PT_BASE) {
        struct zmk_behavior_binding base;
        uint8_t base_layer = 0;
        if (!chordis_pt_binding_take(CHORDIS_PT_OWNER_PASSTHROUGH, pos, &base, &base_layer)) {
            LOG_ERR("passthrough: missing stored binding on release pos=%d", pos);
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding_event base_event = event;
        base_event.layer = (zmk_keymap_layer_id_t)base_layer;
        LOG_DBG("passthrough: releasing layer %u binding %s pos=%d",
                base_layer, base.behavior_dev, pos);
        int ret = chordis_binding_release_or_defer(&base, base_event);
        return ret < 0 ? ret : ZMK_BEHAVIOR_OPAQUE;
    }

    if (mode == PT_NONE || mode == PT_SUPPRESSED) {
        return ZMK_BEHAVIOR_OPAQUE;
    }

    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_passthrough_config *cfg = dev->config;

    LOG_DBG("passthrough: releasing inner binding %s pos=%d",
            cfg->binding.behavior_dev, pos);

    int ret = chordis_binding_release_or_defer(&cfg->binding, event);
    return ret < 0 ? ret : ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_passthrough_driver_api = {
    .binding_pressed = cdis_pt_binding_pressed,
    .binding_released = cdis_pt_binding_released,
};

static int behavior_cdis_passthrough_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_passthrough_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

#define NCPT_INST(n)                                                                               \
    static const struct behavior_cdis_passthrough_config                                         \
        behavior_cdis_passthrough_config_##n = {                                                 \
            .binding = ZMK_KEYMAP_EXTRACT_BINDING(0, DT_DRV_INST(n)),                             \
            .boundary_only = DT_INST_PROP(n, boundary_only),                                      \
        };                                                                                        \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_cdis_passthrough_init, NULL, NULL,                        \
                            &behavior_cdis_passthrough_config_##n, POST_KERNEL,                  \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_passthrough_driver_api);

DT_INST_FOREACH_STATUS_OKAY(NCPT_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
