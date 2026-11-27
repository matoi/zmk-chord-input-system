/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA mode toggle behavior.
 * &cdis_on activates the NICOLA layer + sends LANG1 (IME kana on).
 * &cdis_off flushes the state machine, deactivates the layer, sends LANG2.
 * Both are idempotent.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_toggle

#include <errno.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>

#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

enum cdis_toggle_action {
    NICOLA_TOGGLE_ON,
    NICOLA_TOGGLE_OFF,
};

struct behavior_cdis_toggle_config {
    enum cdis_toggle_action action;
    uint32_t ime_keycode;
};

static int cdis_toggle_binding_pressed(struct zmk_behavior_binding *binding,
                                         struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_toggle_config *cfg = dev->config;
    uint32_t layer = binding->param1;

    LOG_DBG("position %d action %s layer %d ime 0x%02x", event.position,
            cfg->action == NICOLA_TOGGLE_ON ? "on" : "off", layer, cfg->ime_keycode);

    if (chordis_binding_release_pending()) {
        LOG_ERR("toggle suppressed while binding release is pending: pos=%d",
                event.position);
        return -EAGAIN;
    }

    /* Flush state machine before turning off. Keep armed pending_off and
     * pt_word state intact if flush fails so nothing is lost on retry. */
    if (cfg->action == NICOLA_TOGGLE_OFF) {
        int flush_ret = chordis_engine_flush(event.timestamp);
        if (flush_ret < 0) {
            LOG_ERR("mode-off flush failed: err=%d; keeping layer active",
                    flush_ret);
            return flush_ret;
        }
    }

    /* Clear any armed deferred mode-off and silently retire &cdis_pt_word
     * before switching so the keycode listener does not emit a duplicate
     * LANG1 on &cdis_on or a spurious LANG1 on &cdis_off. */
    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    int ret;
    if (cfg->action == NICOLA_TOGGLE_ON) {
        if (chordis_engine_is_layer_suppressed()) {
            /* Layer activation is suppressed (normal-layout mode): keep default
             * layer active and only notify logical IME ON + tap LANG1. */
            ret = 0;
            chordis_notify_local_mode_change(true);
        } else {
            ret = zmk_keymap_layer_activate(layer);
            if (ret >= 0) {
                chordis_set_active_layer(layer);
                chordis_notify_local_mode_change(true);
            }
        }
    } else {
        ret = zmk_keymap_layer_deactivate(layer);
        if (ret >= 0) {
            chordis_clear_active_layer();
            chordis_notify_local_mode_change(false);
        }
    }
    LOG_DBG("layer %s layer=%d ret=%d", cfg->action == NICOLA_TOGGLE_ON ? "activate" : "deactivate",
            layer, ret);

    /* Keep layer state and the host IME in sync if layer mutation fails. */
    if (ret >= 0) {
        if (cfg->ime_keycode != 0) {
            raise_zmk_keycode_state_changed_from_encoded(cfg->ime_keycode, true, event.timestamp);
            raise_zmk_keycode_state_changed_from_encoded(cfg->ime_keycode, false, event.timestamp);
        }
    } else {
        LOG_ERR("layer mutation failed: layer=%d ret=%d", layer, ret);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_toggle_binding_released(struct zmk_behavior_binding *binding,
                                          struct zmk_behavior_binding_event event) {
    LOG_DBG("position %d", event.position);
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_toggle_driver_api = {
    .binding_pressed = cdis_toggle_binding_pressed,
    .binding_released = cdis_toggle_binding_released,
};

#define NCTOG_INST(n)                                                                              \
    static const struct behavior_cdis_toggle_config behavior_cdis_toggle_config_##n = {         \
        .action = DT_ENUM_IDX(DT_DRV_INST(n), toggle_action),                                     \
        .ime_keycode = DT_INST_PROP(n, ime_keycode),                                               \
    };                                                                                             \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, NULL, &behavior_cdis_toggle_config_##n, POST_KERNEL,  \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_toggle_driver_api);

DT_INST_FOREACH_STATUS_OKAY(NCTOG_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
