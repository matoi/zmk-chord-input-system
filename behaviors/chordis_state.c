/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified Chordis state snapshot builder and ZMK event publisher
 * (zmk_chordis_state_changed). Compiled into CONFIG_ZMK_CHORDIS_CORE so LED,
 * OLED, Prospector, and other ZMK widgets can observe Chordis state with or
 * without CONFIG_ZMK_CHORDIS_HOST_SYNC.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>

#ifndef CHORDIS_HOST_TEST
#include <zmk-chordis/events/state_changed.h>

ZMK_EVENT_IMPL(zmk_chordis_state_changed);
#endif

static K_MUTEX_DEFINE(chordis_state_mutex);
static atomic_t active_helper_known;
static bool last_published_valid;
static struct chordis_state last_published_state;

#ifdef CHORDIS_HOST_TEST
static chordis_state_event_cb_t test_state_event_cb;
#endif

static void build_state_snapshot(struct chordis_state *out) {
    int slot = chordis_sources_get_active_endpoint_slot();
    bool has_layers = chordis_sources_has_any_layer();
    bool no_source_layers = !has_layers;
    bool suppressed = no_source_layers || chordis_slot_get_suppress_layer(slot);
    bool helper_known = atomic_get(&active_helper_known) != 0;
    int raw_layer = chordis_engine_get_active_layer();
    uint8_t active_layer = (raw_layer > 0 && raw_layer < 255) ? (uint8_t)raw_layer : 0u;
    uint8_t cur = chordis_get_current_source_id();
    uint8_t source_id;

    if (helper_known) {
        source_id = cur;
    } else if (active_layer > 0u) {
        if (chordis_source_layer_for_id(cur) == (int)active_layer) {
            source_id = cur;
        } else {
            source_id = chordis_source_id_for_layer((int)active_layer);
        }
    } else if (suppressed) {
        /* Preserve logical source_id while layer activation is suppressed so
         * &cdis_layer ENABLE can restore its mapped layer. */
        source_id = cur;
    } else if (chordis_source_layer_for_id(cur) == 0) {
        source_id = cur;
    } else {
        source_id = 0u;
    }

    bool ime_on = (source_id != 0u && source_id != CHORDIS_SOURCE_UNMAPPED);
    bool source_registered =
        (source_id == 0u) ||
        (source_id != CHORDIS_SOURCE_UNMAPPED && chordis_source_find(source_id) != NULL);

    out->source_id = source_id;
    out->active_layer = active_layer;
    out->endpoint = chordis_endpoint_slot_to_id(slot);
    out->profile_id = chordis_slot_get_profile_id(slot);
    out->ime_on = ime_on;
    out->layer_suppressed = suppressed;
    out->helper_known = helper_known;
    out->pt_word = chordis_is_pt_word_active();
    out->pending_off = chordis_engine_is_pending_off();
    out->source_registered = source_registered;
    out->no_source_layers = no_source_layers;
}

static uint16_t compute_state_diff(const struct chordis_state *prev,
                                   const struct chordis_state *curr) {
    uint16_t changed = 0u;

    if (prev->source_id != curr->source_id ||
        prev->ime_on != curr->ime_on ||
        prev->source_registered != curr->source_registered) {
        changed |= CHORDIS_STATE_CHANGED_SOURCE_ID;
    }
    if (prev->active_layer != curr->active_layer) {
        changed |= CHORDIS_STATE_CHANGED_ACTIVE_LAYER;
    }
    if (prev->layer_suppressed != curr->layer_suppressed ||
        prev->no_source_layers != curr->no_source_layers) {
        changed |= CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED;
    }
    if (prev->helper_known != curr->helper_known) {
        changed |= CHORDIS_STATE_CHANGED_HELPER_KNOWN;
    }
    if (prev->pt_word != curr->pt_word) {
        changed |= CHORDIS_STATE_CHANGED_PT_WORD;
    }
    if (prev->pending_off != curr->pending_off) {
        changed |= CHORDIS_STATE_CHANGED_PENDING_OFF;
    }
    if (prev->endpoint != curr->endpoint) {
        changed |= CHORDIS_STATE_CHANGED_ENDPOINT;
    }
    if (prev->profile_id != curr->profile_id) {
        changed |= CHORDIS_STATE_CHANGED_PROFILE;
    }

    return changed;
}

void chordis_get_state(struct chordis_state *out) {
    if (out == NULL) {
        return;
    }
    build_state_snapshot(out);
}

void chordis_state_set_active_helper_known(bool known) {
    atomic_set(&active_helper_known, known ? 1 : 0);
}

void chordis_state_seed(void) {
    struct chordis_state snap;
    build_state_snapshot(&snap);

    k_mutex_lock(&chordis_state_mutex, K_FOREVER);
    last_published_state = snap;
    last_published_valid = true;
    k_mutex_unlock(&chordis_state_mutex);
}

void chordis_state_publish(void) {
    struct chordis_state snap;
    build_state_snapshot(&snap);

    uint16_t changed = 0u;

    k_mutex_lock(&chordis_state_mutex, K_FOREVER);
    if (!last_published_valid) {
        changed = CHORDIS_STATE_CHANGED_SOURCE_ID |
                  CHORDIS_STATE_CHANGED_ACTIVE_LAYER |
                  CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED |
                  CHORDIS_STATE_CHANGED_HELPER_KNOWN |
                  CHORDIS_STATE_CHANGED_PT_WORD |
                  CHORDIS_STATE_CHANGED_PENDING_OFF |
                  CHORDIS_STATE_CHANGED_ENDPOINT |
                  CHORDIS_STATE_CHANGED_PROFILE;
        last_published_state = snap;
        last_published_valid = true;
    } else {
        changed = compute_state_diff(&last_published_state, &snap);
        if (changed != 0u) {
            last_published_state = snap;
        }
    }
    k_mutex_unlock(&chordis_state_mutex);

    if (changed == 0u) {
        return;
    }

#ifdef CHORDIS_HOST_TEST
    chordis_state_event_cb_t cb = test_state_event_cb;
    if (cb != NULL) {
        cb(&snap, changed);
    }
#else
    raise_zmk_chordis_state_changed((struct zmk_chordis_state_changed){
        .state = snap,
        .changed = changed,
    });
#endif
}

#ifdef CHORDIS_HOST_TEST
void chordis_state_register_event_cb_for_test(chordis_state_event_cb_t cb) {
    test_state_event_cb = cb;
}

void chordis_state_reset_for_test(void) {
    atomic_set(&active_helper_known, 0);
    k_mutex_lock(&chordis_state_mutex, K_FOREVER);
    memset(&last_published_state, 0, sizeof(last_published_state));
    last_published_valid = false;
    k_mutex_unlock(&chordis_state_mutex);
}
#endif
