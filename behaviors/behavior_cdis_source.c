/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified Chordis input source switch behavior (&cdis_src <source_id>).
 * Idempotently flushes any pending chord input, clears armed pending_off and
 * &cdis_pt_word, switches between source layers (unless layer_suppressed),
 * notifies core/host_sync of the new numeric source_id, and taps the source's
 * configured OS switch keycode.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_source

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
#include <zmk-chordis/sources.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int cdis_source_binding_pressed(struct zmk_behavior_binding *binding,
                                       struct zmk_behavior_binding_event event) {
    if (binding->param1 >= CHORDIS_SOURCE_UNMAPPED) {
        LOG_ERR("cdis_src: invalid source_id %u", binding->param1);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    uint8_t target_id = (uint8_t)binding->param1;
    const struct chordis_input_source *src = chordis_source_find(target_id);
    if (src == NULL) {
        LOG_ERR("cdis_src: source_id %u is not registered", target_id);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    LOG_DBG("position %d source_id %u layer %u keycode 0x%08x",
            event.position, src->source_id, src->layer, src->keycode);

    if (chordis_binding_release_pending()) {
        LOG_ERR("cdis_src suppressed while binding release is pending: pos=%d",
                event.position);
        return -EAGAIN;
    }

    /* Commit pending chord input before changing IME/input source or layer
     * (spec §9 external binding boundary). Keep armed pending_off and pt_word
     * intact if flush fails so nothing is lost on retry. */
    if (chordis_engine_get_active_layer() > 0) {
        int flush_ret = chordis_engine_flush(event.timestamp);
        if (flush_ret < 0) {
            LOG_ERR("cdis_src flush failed: err=%d; keeping current layer",
                    flush_ret);
            return flush_ret;
        }
    }

    /* Clear any armed deferred transition and silently retire &cdis_pt_word
     * before switching so the keycode listener does not emit a duplicate or
     * spurious restore keycode. */
    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    int ret = 0;
    int cur_layer = chordis_engine_get_active_layer();
    int next_layer = (int)src->layer;

    if (!chordis_engine_is_layer_suppressed()) {
        if (cur_layer > 0 && cur_layer != next_layer) {
            ret = zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)cur_layer);
            if (ret >= 0) {
                chordis_clear_active_layer();
            }
        }
        if (ret >= 0 && next_layer > 0) {
            if (cur_layer != next_layer) {
                ret = zmk_keymap_layer_activate((zmk_keymap_layer_id_t)next_layer);
            }
            if (ret >= 0) {
                chordis_set_active_layer(next_layer);
            }
        } else if (ret >= 0 && next_layer == 0) {
            chordis_clear_active_layer();
        }
    } else if (cur_layer > 0) {
        /* Layer activation is suppressed: ensure no stale source layer remains active. */
        ret = zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)cur_layer);
        if (ret >= 0) {
            chordis_clear_active_layer();
        }
    }

    if (ret >= 0) {
        chordis_set_current_source_id(src->source_id);
        chordis_notify_local_src_pressed(src->source_id, event.timestamp);
        if (src->keycode != 0) {
            raise_zmk_keycode_state_changed_from_encoded(
                src->keycode, true, event.timestamp);
            raise_zmk_keycode_state_changed_from_encoded(
                src->keycode, false, event.timestamp);
        }
    } else {
        LOG_ERR("cdis_src layer mutation failed: cur=%d next=%d ret=%d",
                cur_layer, next_layer, ret);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_source_binding_released(struct zmk_behavior_binding *binding,
                                        struct zmk_behavior_binding_event event) {
    (void)binding;
    LOG_DBG("position %d", event.position);
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_source_driver_api = {
    .binding_pressed = cdis_source_binding_pressed,
    .binding_released = cdis_source_binding_released,
};

static int behavior_cdis_source_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_source_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

#define CDIS_SRC_BEHAVIOR_INST(n)                                                                  \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_cdis_source_init, NULL, NULL, NULL, POST_KERNEL,          \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_source_driver_api);

DT_INST_FOREACH_STATUS_OKAY(CDIS_SRC_BEHAVIOR_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
