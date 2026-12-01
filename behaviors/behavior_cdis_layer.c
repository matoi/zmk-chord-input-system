/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Standalone Chordis source layer enable/disable behavior (&cdis_layer <mode>).
 * Toggles, enables, or disables source-layer activation (suppress_layer) for the
 * active endpoint slot without emitting OS IME switch keycodes. When Host Input
 * Source Sync is active on the current endpoint, notifies host_sync so it emits
 * EVT(SYNC_REQ | LAYER_MODE_CHANGED) to synchronize the host bridge UI and probe
 * bridge liveness.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_layer

#include <errno.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>

#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/endpoints.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int cdis_layer_binding_pressed(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    uint32_t mode = binding->param1;
    if (mode != CDIS_LAYER_TOGGLE &&
        mode != CDIS_LAYER_ENABLE &&
        mode != CDIS_LAYER_DISABLE) {
        LOG_ERR("cdis_layer: invalid mode %u", mode);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (chordis_binding_release_pending()) {
        LOG_ERR("cdis_layer suppressed while binding release is pending: pos=%d",
                event.position);
        return -EAGAIN;
    }

    if (chordis_engine_get_active_layer() > 0) {
        int flush_ret = chordis_engine_flush(event.timestamp);
        if (flush_ret < 0) {
            LOG_ERR("cdis_layer flush failed: err=%d; keeping current state",
                    flush_ret);
            return flush_ret;
        }
    }

    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    int slot = chordis_sources_get_active_endpoint_slot();
    bool cur_suppress = chordis_slot_get_suppress_layer(slot);
    bool new_suppress;
    switch (mode) {
    case CDIS_LAYER_TOGGLE:
        new_suppress = !cur_suppress;
        break;
    case CDIS_LAYER_ENABLE:
        new_suppress = false;
        break;
    case CDIS_LAYER_DISABLE:
    default:
        new_suppress = true;
        break;
    }

    chordis_slot_set_suppress_layer(slot, new_suppress);

    bool effective_suppressed = chordis_active_is_layer_suppressed();
    int cur_layer = chordis_engine_get_active_layer();
    int target_layer = 0;
    if (!effective_suppressed) {
        int mapped = chordis_source_layer_for_id(chordis_get_current_source_id());
        if (mapped > 0) {
            target_layer = mapped;
        }
    }

    int ret = 0;
    if (cur_layer > 0 && cur_layer != target_layer) {
        ret = zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)cur_layer);
        if (ret >= 0) {
            chordis_clear_active_layer();
        }
    }
    if (ret >= 0 && target_layer > 0) {
        if (cur_layer != target_layer) {
            ret = zmk_keymap_layer_activate((zmk_keymap_layer_id_t)target_layer);
        }
        if (ret >= 0) {
            chordis_set_active_layer(target_layer);
        }
    } else if (ret >= 0 && target_layer == 0) {
        chordis_clear_active_layer();
    }

    if (ret >= 0) {
        chordis_engine_set_sync_state(chordis_engine_is_host_ime_on(),
                                      effective_suppressed);
        chordis_notify_local_layer_change(new_suppress, event.timestamp);
    } else {
        /* Roll back slot state if layer mutation failed. */
        chordis_slot_set_suppress_layer(slot, cur_suppress);
        LOG_ERR("cdis_layer mutation failed: cur=%d target=%d ret=%d",
                cur_layer, target_layer, ret);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_layer_binding_released(struct zmk_behavior_binding *binding,
                                       struct zmk_behavior_binding_event event) {
    (void)binding;
    LOG_DBG("position %d", event.position);
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_layer_driver_api = {
    .binding_pressed = cdis_layer_binding_pressed,
    .binding_released = cdis_layer_binding_released,
};

static int behavior_cdis_layer_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_layer_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

#define CDIS_LAYER_BEHAVIOR_INST(n)                                                                \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_cdis_layer_init, NULL, NULL, NULL, POST_KERNEL,            \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_layer_driver_api);

DT_INST_FOREACH_STATUS_OKAY(CDIS_LAYER_BEHAVIOR_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
