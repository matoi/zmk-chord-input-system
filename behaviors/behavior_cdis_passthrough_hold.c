/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Chordis passthrough hold behavior (&cdis_pt_hold).
 *
 * While held, acquires the shared passthrough state so all Chordis character,
 * thumb, and conditional passthrough keys directly invoke the same-position
 * binding on the default layer, without changing active layers or tapping any
 * OS IME keycode.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_passthrough_hold

#include <errno.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/behavior.h>
#include <zmk/matrix.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static bool pt_hold_held[ZMK_KEYMAP_LEN];

static const struct behavior_driver_api behavior_cdis_pt_hold_driver_api;

static int pt_hold_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_pt_hold_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

static int pt_hold_binding_pressed(struct zmk_behavior_binding *binding,
                                   struct zmk_behavior_binding_event event) {
    (void)binding;
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(pt_hold_held)) {
        LOG_ERR("passthrough-hold: position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (pt_hold_held[pos]) {
        return ZMK_BEHAVIOR_OPAQUE;
    }

    /* Commit pending chord input before passthrough changes how subsequent keys
     * are interpreted (spec §9 / §10.1). */
    int ret = chordis_engine_commit_before_external_binding(event.timestamp);
    if (ret < 0) {
        LOG_ERR("passthrough-hold: commit failed pos=%u err=%d", pos, ret);
        return ret;
    }

    pt_hold_held[pos] = true;
    chordis_passthrough_state_acquire();
    LOG_DBG("passthrough-hold: acquired pos=%u", pos);
    return ZMK_BEHAVIOR_OPAQUE;
}

static int pt_hold_binding_released(struct zmk_behavior_binding *binding,
                                    struct zmk_behavior_binding_event event) {
    (void)binding;
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(pt_hold_held)) {
        LOG_ERR("passthrough-hold: position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }

    if (pt_hold_held[pos]) {
        pt_hold_held[pos] = false;
        chordis_passthrough_state_release();
        LOG_DBG("passthrough-hold: released pos=%u", pos);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_pt_hold_driver_api = {
    .binding_pressed = pt_hold_binding_pressed,
    .binding_released = pt_hold_binding_released,
};

#define PT_HOLD_INST(n)                                                                            \
    BEHAVIOR_DT_INST_DEFINE(n, pt_hold_init, NULL, NULL, NULL, POST_KERNEL,                        \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_pt_hold_driver_api);

DT_INST_FOREACH_STATUS_OKAY(PT_HOLD_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
