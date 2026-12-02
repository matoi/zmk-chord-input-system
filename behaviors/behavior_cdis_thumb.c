/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA thumb key behavior.
 * Each instance is configured with a side (left/right) and a tap binding
 * (e.g. &kp SPACE). The keymap supplies the tap parameter via binding-cells.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_thumb

#include <string.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/release_retry.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

enum thumb_pt_mode {
    THUMB_PT_NONE = 0,
    THUMB_PT_BASE,
    THUMB_PT_SUPPRESSED,
};

static uint8_t thumb_pt_state[ZMK_KEYMAP_LEN];

struct behavior_cdis_thumb_config {
    enum chordis_thumb_side side;
    const char *tap_behavior_dev;
};

static const struct behavior_driver_api behavior_cdis_thumb_driver_api;

static int cdis_thumb_binding_pressed(struct zmk_behavior_binding *binding,
                                        struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(thumb_pt_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    if (chordis_binding_release_pending()) {
        LOG_ERR("thumb press suppressed while binding release is pending: pos=%d", pos);
        thumb_pt_state[pos] = THUMB_PT_SUPPRESSED;
        return ZMK_BEHAVIOR_OPAQUE;
    }

    int completed_layer =
        chordis_engine_complete_pending_off_if_ready(event.timestamp);
    bool should_pt = chordis_should_passthrough();

    if (completed_layer >= 0 || should_pt) {
        zmk_keymap_layer_id_t target_layer =
            (completed_layer > 0 && !should_pt)
                ? (zmk_keymap_layer_id_t)completed_layer
                : zmk_keymap_layer_default();
        const struct zmk_behavior_binding *base =
            zmk_keymap_get_layer_binding_at_idx(target_layer, pos);
        if (base == NULL || base->behavior_dev == NULL) {
            LOG_ERR("thumb passthrough: missing layer %d binding at pos=%d",
                    target_layer, pos);
            thumb_pt_state[pos] = THUMB_PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }
        /* If a deferred transition switched to another Chordis layer whose
         * binding at this position is also a chord-input thumb behavior, handle
         * it inline to avoid recursive thumb_pt_state corruption. */
        if (target_layer != zmk_keymap_layer_default()) {
            const struct device *target_dev = zmk_behavior_get_binding(base->behavior_dev);
            if (target_dev != NULL && target_dev->api == &behavior_cdis_thumb_driver_api) {
                binding = (struct zmk_behavior_binding *)base;
                event.layer = target_layer;
                goto handle_chord_thumb;
            }
        } else if (strcmp(base->behavior_dev, binding->behavior_dev) == 0) {
            LOG_ERR("thumb passthrough: recursive default-layer binding at pos=%d", pos);
            thumb_pt_state[pos] = THUMB_PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding base_copy = *base;
        if (!chordis_pt_binding_store(CHORDIS_PT_OWNER_THUMB, pos, &base_copy,
                                      (uint8_t)target_layer)) {
            LOG_ERR("thumb passthrough: active binding table full at pos=%d", pos);
            thumb_pt_state[pos] = THUMB_PT_SUPPRESSED;
            return ZMK_BEHAVIOR_OPAQUE;
        }
        struct zmk_behavior_binding_event base_event = event;
        base_event.layer = target_layer;
        int ret = zmk_behavior_invoke_binding(&base_copy, base_event, true);
        if (ret < 0) {
            chordis_pt_binding_take(CHORDIS_PT_OWNER_THUMB, pos, NULL, NULL);
            LOG_ERR("thumb passthrough: layer %d press failed pos=%d err=%d",
                    target_layer, pos, ret);
            thumb_pt_state[pos] = THUMB_PT_SUPPRESSED;
            return ret;
        }
        thumb_pt_state[pos] = THUMB_PT_BASE;
        return ZMK_BEHAVIOR_OPAQUE;
    }

handle_chord_thumb:
    thumb_pt_state[pos] = THUMB_PT_NONE;

    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_thumb_config *cfg = dev->config;

    /* Build the tap binding: device name from DT, param from keymap cell */
    struct zmk_behavior_binding tap = {
        .behavior_dev = cfg->tap_behavior_dev,
        .param1 = binding->param1,
    };

    LOG_DBG(">>> THUMB PRESSED pos=%d side=%d param1=0x%08x dev=%s",
            event.position, cfg->side, binding->param1, cfg->tap_behavior_dev);

    chordis_on_thumb_pressed(cfg->side, &tap, event);

    return ZMK_BEHAVIOR_OPAQUE;
}

static int cdis_thumb_binding_released(struct zmk_behavior_binding *binding,
                                         struct zmk_behavior_binding_event event) {
    uint32_t pos = event.position;
    if (pos >= ARRAY_SIZE(thumb_pt_state)) {
        LOG_ERR("position %u is outside the physical keymap", pos);
        return ZMK_BEHAVIOR_OPAQUE;
    }
    if (thumb_pt_state[pos] != THUMB_PT_NONE) {
        enum thumb_pt_mode mode = thumb_pt_state[pos];
        thumb_pt_state[pos] = THUMB_PT_NONE;
        if (mode == THUMB_PT_BASE) {
            struct zmk_behavior_binding base;
            uint8_t base_layer = 0;
            if (!chordis_pt_binding_take(CHORDIS_PT_OWNER_THUMB, pos, &base, &base_layer)) {
                LOG_ERR("thumb passthrough: missing stored binding on release pos=%d", pos);
                return ZMK_BEHAVIOR_OPAQUE;
            }
            struct zmk_behavior_binding_event base_event = event;
            base_event.layer = (zmk_keymap_layer_id_t)base_layer;
            int ret = chordis_binding_release_or_defer(&base, base_event);
            return ret < 0 ? ret : ZMK_BEHAVIOR_OPAQUE;
        }
        return ZMK_BEHAVIOR_OPAQUE;
    }

    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_thumb_config *cfg = dev->config;

    LOG_DBG(">>> THUMB RELEASED pos=%d side=%d", event.position, cfg->side);

    chordis_on_thumb_released(cfg->side, event);

    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_thumb_driver_api = {
    .binding_pressed = cdis_thumb_binding_pressed,
    .binding_released = cdis_thumb_binding_released,
};

static int behavior_cdis_thumb_init(const struct device *dev) {
    (void)dev;
    chordis_register_behavior_api(&behavior_cdis_thumb_driver_api,
                                  CHORDIS_BINDING_THUMB, NULL);
    return 0;
}

#define NCT_INST(n)                                                                                \
    static const struct behavior_cdis_thumb_config behavior_cdis_thumb_config_##n = {           \
        .side = DT_ENUM_IDX(DT_DRV_INST(n), side),                                                \
        .tap_behavior_dev = DEVICE_DT_NAME(DT_INST_PHANDLE_BY_IDX(n, bindings, 0)),               \
    };                                                                                             \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_cdis_thumb_init, NULL, NULL,                              \
                            &behavior_cdis_thumb_config_##n, POST_KERNEL,                         \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_thumb_driver_api);

DT_INST_FOREACH_STATUS_OKAY(NCT_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
