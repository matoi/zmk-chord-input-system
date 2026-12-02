/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified public state snapshot and change-tracking API for Chordis.
 * Available from CONFIG_ZMK_CHORDIS_CORE regardless of whether Host Input
 * Source Sync (CONFIG_ZMK_CHORDIS_HOST_SYNC) is enabled.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zmk-chordis/endpoints.h>
#include <zmk-chordis/sources.h>

/* Compact state bitmask flags (for BLE/Prospector widgets or wire encoding). */
#define CHORDIS_STATE_FLAG_IME_ON            (1u << 0)
#define CHORDIS_STATE_FLAG_LAYER_SUPPRESSED  (1u << 1)
#define CHORDIS_STATE_FLAG_HELPER_KNOWN      (1u << 2)
#define CHORDIS_STATE_FLAG_PT_WORD           (1u << 3)
#define CHORDIS_STATE_FLAG_PENDING_OFF       (1u << 4)
#define CHORDIS_STATE_FLAG_SOURCE_REGISTERED (1u << 5)
#define CHORDIS_STATE_FLAG_NO_SOURCE_LAYERS  (1u << 6)

/* Bitmask of changed fields carried by struct zmk_chordis_state_changed. */
#define CHORDIS_STATE_CHANGED_SOURCE_ID        (1u << 0) /* source_id, ime_on, source_registered */
#define CHORDIS_STATE_CHANGED_ACTIVE_LAYER     (1u << 1) /* active_layer */
#define CHORDIS_STATE_CHANGED_LAYER_SUPPRESSED (1u << 2) /* layer_suppressed, no_source_layers */
#define CHORDIS_STATE_CHANGED_HELPER_KNOWN     (1u << 3) /* helper_known */
#define CHORDIS_STATE_CHANGED_PT_WORD          (1u << 4) /* pt_word */
#define CHORDIS_STATE_CHANGED_PENDING_OFF      (1u << 5) /* pending_off */
#define CHORDIS_STATE_CHANGED_ENDPOINT         (1u << 6) /* endpoint */
#define CHORDIS_STATE_CHANGED_PROFILE          (1u << 7) /* profile_id */

/**
 * Snapshot of Chordis runtime state on the currently active output endpoint.
 */
struct chordis_state {
    uint8_t source_id;      /* 0..=254, or CHORDIS_SOURCE_UNMAPPED (0xFF) */
    uint8_t active_layer;   /* 0 = default layer, 1..=254 = active source layer */
    uint8_t endpoint;       /* CDIS_EP_USB / CDIS_EP_BLE(0..15) / CDIS_EP_UNKNOWN */
    uint8_t profile_id;     /* 0..=254, or CHORDIS_PROFILE_NONE (0xFF) */
    bool ime_on;            /* source_id != 0 && source_id != CHORDIS_SOURCE_UNMAPPED */
    bool layer_suppressed;  /* effective suppression: slot suppress_layer || no_source_layers */
    bool helper_known;      /* true when host sync helper is reachable on active endpoint */
    bool pt_word;           /* true while &cdis_pt_word is active */
    bool pending_off;       /* true while a deferred layer transition / auto-off is armed */
    bool source_registered; /* true if source_id is 0 or registered in active profile */
    bool no_source_layers;  /* true if active profile has no layer > 0 sources */
};

/**
 * Pack the boolean state flags into a single byte for compact transport
 * (e.g. BLE status advertising for Prospector / dongles).
 */
static inline uint8_t chordis_state_pack_flags(const struct chordis_state *s) {
    if (s == NULL) {
        return 0u;
    }
    uint8_t flags = 0u;
    if (s->ime_on) {
        flags |= CHORDIS_STATE_FLAG_IME_ON;
    }
    if (s->layer_suppressed) {
        flags |= CHORDIS_STATE_FLAG_LAYER_SUPPRESSED;
    }
    if (s->helper_known) {
        flags |= CHORDIS_STATE_FLAG_HELPER_KNOWN;
    }
    if (s->pt_word) {
        flags |= CHORDIS_STATE_FLAG_PT_WORD;
    }
    if (s->pending_off) {
        flags |= CHORDIS_STATE_FLAG_PENDING_OFF;
    }
    if (s->source_registered) {
        flags |= CHORDIS_STATE_FLAG_SOURCE_REGISTERED;
    }
    if (s->no_source_layers) {
        flags |= CHORDIS_STATE_FLAG_NO_SOURCE_LAYERS;
    }
    return flags;
}

/**
 * Populate *out with the current Chordis state snapshot for the active endpoint.
 */
void chordis_get_state(struct chordis_state *out);

/**
 * Internal coordination helpers used by Chordis core, behaviors, and host_sync.
 */
void chordis_state_set_active_helper_known(bool known);
void chordis_state_seed(void);
void chordis_state_publish(void);

#ifdef CHORDIS_HOST_TEST
typedef void (*chordis_state_event_cb_t)(const struct chordis_state *state,
                                         uint16_t changed);
void chordis_state_register_event_cb_for_test(chordis_state_event_cb_t cb);
void chordis_state_reset_for_test(void);
#endif
