/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/sys/atomic.h>

#include <dt-bindings/zmk/modifiers.h>
#include <zmk/hid.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>

static atomic_t passthrough_active_count;

#define CHORDIS_ANY_MODS (MOD_LCTL | MOD_RCTL | MOD_LSFT | MOD_RSFT | \
                          MOD_LALT | MOD_RALT | MOD_LGUI | MOD_RGUI)

#ifndef CHORDIS_HOST_TEST

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

#define CDIS_CONFIG_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(zmk_chord_input_config)

#if DT_NODE_HAS_PROP(CDIS_CONFIG_NODE, passthrough_behaviors)

#define CDIS_PASSTHROUGH_PROVIDER(node_id, prop, idx) \
    DEVICE_DT_GET(DT_PHANDLE_BY_IDX(node_id, prop, idx)),

static const struct device *const passthrough_providers[] = {
    DT_FOREACH_PROP_ELEM(CDIS_CONFIG_NODE, passthrough_behaviors,
                         CDIS_PASSTHROUGH_PROVIDER)
};

static bool external_passthrough_provider_active(void) {
    for (size_t i = 0; i < ARRAY_SIZE(passthrough_providers); i++) {
        const struct device *provider = passthrough_providers[i];
        bool active = false;

        if (provider == NULL || provider->data == NULL ||
            !device_is_ready(provider)) {
            continue;
        }

        /*
         * passthrough-behaviors is an explicit provider ABI: the first data
         * member is bool active. memcpy reads that declared prefix without
         * violating strict aliasing by casting an unrelated private struct.
         */
        memcpy(&active, provider->data, sizeof(active));
        if (active) {
            return true;
        }
    }

    return false;
}

#else

static bool external_passthrough_provider_active(void) {
    return false;
}

#endif /* DT_NODE_HAS_PROP(..., passthrough_behaviors) */

#else

static bool external_passthrough_provider_active(void) {
    return false;
}

#endif /* CHORDIS_HOST_TEST */

void chordis_passthrough_state_acquire(void) {
    atomic_inc(&passthrough_active_count);
}

void chordis_passthrough_state_release(void) {
    atomic_val_t current;

    do {
        current = atomic_get(&passthrough_active_count);
        if (current <= 0) {
            return;
        }
    } while (!atomic_cas(&passthrough_active_count, current, current - 1));
}

bool chordis_is_passthrough_behavior_active(void) {
    return atomic_get(&passthrough_active_count) > 0 ||
           external_passthrough_provider_active();
}

bool chordis_should_passthrough(void) {
    return chordis_is_hold_active() ||
           chordis_is_passthrough_behavior_active() ||
           (zmk_hid_get_explicit_mods() & CHORDIS_ANY_MODS);
}
