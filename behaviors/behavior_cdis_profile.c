/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Standalone Chordis input source profile switch behavior (&cdis_prof <arg>).
 * Dynamically switches the active endpoint slot's source list profile on both
 * USB and BLE without altering suppress_layer or emitting OS IME keycodes.
 * When Host Input Source Sync is active on the current endpoint, notifies
 * host_sync so it emits EVT(SYNC_REQ, flags2 = PROFILE_CHANGED) to synchronize
 * the host bridge UI and probe bridge liveness.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_profile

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

static int cdis_profile_binding_pressed(struct zmk_behavior_binding *binding,
                                        struct zmk_behavior_binding_event event) {
    uint32_t arg = binding->param1;
    bool is_explicit = (arg < CHORDIS_PROFILE_NONE);
    bool is_special = (arg == CDIS_PROF_NEXT ||
                       arg == CDIS_PROF_PREV ||
                       arg == CDIS_PROF_RESET);
    if (!is_explicit && !is_special) {
        LOG_ERR("cdis_prof: invalid arg 0x%x", arg);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (is_explicit && chordis_profile_index_by_id((uint8_t)arg) < 0) {
        LOG_ERR("cdis_prof: profile_id %u is not registered", arg);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (chordis_binding_release_pending()) {
        LOG_ERR("cdis_prof suppressed while binding release is pending: pos=%d",
                event.position);
        return -EAGAIN;
    }

    if (chordis_engine_get_active_layer() > 0) {
        int flush_ret = chordis_engine_flush(event.timestamp);
        if (flush_ret < 0) {
            LOG_ERR("cdis_prof flush failed: err=%d; keeping current state",
                    flush_ret);
            return flush_ret;
        }
    }

    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    int slot = chordis_sources_get_active_endpoint_slot();
    bool prev_overridden = chordis_slot_is_profile_overridden(slot);
    uint8_t prev_profile_id = chordis_slot_get_profile_id(slot);

    if (is_explicit) {
        (void)chordis_slot_set_profile_by_id(slot, (uint8_t)arg);
    } else if (arg == CDIS_PROF_NEXT) {
        (void)chordis_slot_step_profile(slot, 1);
    } else if (arg == CDIS_PROF_PREV) {
        (void)chordis_slot_step_profile(slot, -1);
    } else {
        chordis_slot_reset_profile(slot);
    }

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
        chordis_notify_local_profile_change(chordis_slot_get_profile_id(slot),
                                            event.timestamp);
    } else {
        /* Roll back profile override if layer mutation failed. */
        if (prev_overridden) {
            (void)chordis_slot_set_profile_by_id(slot, prev_profile_id);
        } else {
            chordis_slot_reset_profile(slot);
        }
        LOG_ERR("cdis_prof layer mutation failed: cur=%d target=%d ret=%d",
                cur_layer, target_layer, ret);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_profile_binding_released(struct zmk_behavior_binding *binding,
                                         struct zmk_behavior_binding_event event) {
    (void)binding;
    LOG_DBG("position %d", event.position);
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_profile_driver_api = {
    .binding_pressed = cdis_profile_binding_pressed,
    .binding_released = cdis_profile_binding_released,
};

static int behavior_cdis_profile_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_profile_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

#define CDIS_PROF_BEHAVIOR_INST(n)                                                                 \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_cdis_profile_init, NULL, NULL, NULL, POST_KERNEL,          \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_profile_driver_api);

DT_INST_FOREACH_STATUS_OKAY(CDIS_PROF_BEHAVIOR_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
