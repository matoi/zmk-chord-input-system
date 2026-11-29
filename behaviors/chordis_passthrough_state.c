/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include <dt-bindings/zmk/modifiers.h>
#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>

#ifndef CONFIG_ZMK_CHORDIS_MAX_TRACKERS
#define CONFIG_ZMK_CHORDIS_MAX_TRACKERS 10
#endif

struct chordis_pt_binding_slot {
    bool in_use;
    uint8_t owner;
    uint8_t layer;
    uint32_t position;
    struct zmk_behavior_binding binding;
};

static struct chordis_pt_binding_slot pt_binding_slots[CONFIG_ZMK_CHORDIS_MAX_TRACKERS];
K_MUTEX_DEFINE(pt_binding_mutex);

static atomic_t passthrough_active_count;
static atomic_t pt_word_active_count;
static chordis_pt_word_silent_deactivate_fn_t pt_word_silent_deactivate_cb;

#define CHORDIS_ANY_MODS (MOD_LCTL | MOD_RCTL | MOD_LSFT | MOD_RSFT | \
                          MOD_LALT | MOD_RALT | MOD_LGUI | MOD_RGUI)

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)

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

void chordis_pt_word_register_silent_deactivate(
    chordis_pt_word_silent_deactivate_fn_t fn) {
    pt_word_silent_deactivate_cb = fn;
}

void chordis_pt_word_state_acquire(void) {
    atomic_inc(&pt_word_active_count);
}

void chordis_pt_word_state_release(void) {
    atomic_val_t current;

    do {
        current = atomic_get(&pt_word_active_count);
        if (current <= 0) {
            return;
        }
    } while (!atomic_cas(&pt_word_active_count, current, current - 1));
}

bool chordis_is_pt_word_active(void) {
    return atomic_get(&pt_word_active_count) > 0;
}

void chordis_pt_word_deactivate_silent(void) {
    if (!chordis_is_pt_word_active()) {
        return;
    }

    if (pt_word_silent_deactivate_cb != NULL) {
        pt_word_silent_deactivate_cb();
        return;
    }

    /* Fallback for host tests where behavior_cdis_passthrough_word.c is not
     * compiled: drain both pt_word and its paired passthrough refcounts. */
    while (chordis_is_pt_word_active()) {
        chordis_pt_word_state_release();
        chordis_passthrough_state_release();
    }
}

bool chordis_pt_binding_store(enum chordis_pt_binding_owner owner,
                              uint32_t position,
                              const struct zmk_behavior_binding *binding,
                              uint8_t layer) {
    if (binding == NULL) {
        return false;
    }

    k_mutex_lock(&pt_binding_mutex, K_FOREVER);
    struct chordis_pt_binding_slot *free_slot = NULL;
    for (int i = 0; i < CONFIG_ZMK_CHORDIS_MAX_TRACKERS; i++) {
        if (pt_binding_slots[i].in_use) {
            if (pt_binding_slots[i].owner == (uint8_t)owner &&
                pt_binding_slots[i].position == position) {
                pt_binding_slots[i].binding = *binding;
                pt_binding_slots[i].layer = layer;
                k_mutex_unlock(&pt_binding_mutex);
                return true;
            }
        } else if (free_slot == NULL) {
            free_slot = &pt_binding_slots[i];
        }
    }
    if (free_slot == NULL) {
        k_mutex_unlock(&pt_binding_mutex);
        return false;
    }
    free_slot->in_use = true;
    free_slot->owner = (uint8_t)owner;
    free_slot->layer = layer;
    free_slot->position = position;
    free_slot->binding = *binding;
    k_mutex_unlock(&pt_binding_mutex);
    return true;
}

bool chordis_pt_binding_take(enum chordis_pt_binding_owner owner,
                             uint32_t position,
                             struct zmk_behavior_binding *out,
                             uint8_t *layer_out) {
    k_mutex_lock(&pt_binding_mutex, K_FOREVER);
    for (int i = 0; i < CONFIG_ZMK_CHORDIS_MAX_TRACKERS; i++) {
        if (pt_binding_slots[i].in_use &&
            pt_binding_slots[i].owner == (uint8_t)owner &&
            pt_binding_slots[i].position == position) {
            if (out != NULL) {
                *out = pt_binding_slots[i].binding;
            }
            if (layer_out != NULL) {
                *layer_out = pt_binding_slots[i].layer;
            }
            pt_binding_slots[i].in_use = false;
            pt_binding_slots[i].layer = 0;
            pt_binding_slots[i].binding.behavior_dev = NULL;
            k_mutex_unlock(&pt_binding_mutex);
            return true;
        }
    }
    k_mutex_unlock(&pt_binding_mutex);
    return false;
}

#ifdef CHORDIS_HOST_TEST
void chordis_pt_binding_clear_all(void) {
    k_mutex_lock(&pt_binding_mutex, K_FOREVER);
    memset(pt_binding_slots, 0, sizeof(pt_binding_slots));
    k_mutex_unlock(&pt_binding_mutex);
}
#endif

bool chordis_should_passthrough(void) {
    return chordis_is_hold_active() ||
           chordis_is_passthrough_behavior_active() ||
           (zmk_hid_get_explicit_mods() & CHORDIS_ANY_MODS);
}
