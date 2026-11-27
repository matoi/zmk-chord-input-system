/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host IME Sync core (S2 unidirectional 8-byte binary protocol).
 * Separates true host OS IME state (ime_on) from Chord Input layer activation
 * (suppress_layer), publishes zmk_chordis_ime_state_changed events, and works
 * both with Chordis layers and standalone normal-layout keyboards.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/passthrough_state.h>
#ifndef CHORDIS_HOST_TEST
#include <zmk-chordis/events/ime_state_changed.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#ifndef CHORDIS_HOST_TEST
ZMK_EVENT_IMPL(zmk_chordis_ime_state_changed);
#endif

#define CHORDIS_SYNC_SLOT_USB      0
#define CHORDIS_SYNC_SLOT_BLE(idx) (1 + (idx))
#define CHORDIS_SYNC_SLOT_COUNT    (1 + CHORDIS_SYNC_MAX_BLE_PROFILES)

struct chordis_sync_slot {
    bool helper_known;
    bool ime_on;
    bool suppress_layer;
};

static K_MUTEX_DEFINE(host_sync_mutex);

#define SYNC_LOCK()   k_mutex_lock(&host_sync_mutex, K_FOREVER)
#define SYNC_UNLOCK() k_mutex_unlock(&host_sync_mutex)

static int sync_target_layer = -1;
static struct chordis_sync_endpoint sync_active_ep = {.ble = false, .profile = -1};
static struct chordis_sync_slot sync_slots[CHORDIS_SYNC_SLOT_COUNT];

static bool last_emitted_valid;
static bool last_emitted_ime_on;
static bool last_emitted_layer_suppressed;

#ifdef CHORDIS_HOST_TEST
static chordis_ime_state_event_cb_t test_ime_event_cb;

void chordis_host_sync_register_ime_event_cb_for_test(
    chordis_ime_state_event_cb_t cb) {
    test_ime_event_cb = cb;
}
#endif

static int endpoint_to_slot(struct chordis_sync_endpoint ep) {
    if (!ep.ble) {
        return CHORDIS_SYNC_SLOT_USB;
    }
    if (ep.profile >= 0 && ep.profile < CHORDIS_SYNC_MAX_BLE_PROFILES) {
        return CHORDIS_SYNC_SLOT_BLE(ep.profile);
    }
    return -1;
}

static uint8_t encode_sender(struct chordis_sync_endpoint ep) {
    if (!ep.ble) {
        return CHORDIS_SYNC_SENDER_USB;
    }
    if (ep.profile >= 0 && ep.profile < CHORDIS_SYNC_MAX_BLE_PROFILES) {
        return (uint8_t)(CHORDIS_SYNC_SENDER_BLE_BASE + ep.profile);
    }
    return CHORDIS_SYNC_SENDER_UNKNOWN;
}

static bool endpoints_equal(struct chordis_sync_endpoint a,
                            struct chordis_sync_endpoint b) {
    if (a.ble != b.ble) {
        return false;
    }
    if (!a.ble) {
        return true;
    }
    return a.profile >= 0 && a.profile == b.profile;
}

static void active_effective_state_locked(bool *ime_on_out,
                                          bool *suppressed_out) {
    int slot_idx = endpoint_to_slot(sync_active_ep);
    bool layerless = (sync_target_layer <= 0);

    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        *ime_on_out = sync_slots[slot_idx].ime_on;
        *suppressed_out = layerless || sync_slots[slot_idx].suppress_layer;
    } else {
        *ime_on_out = (chordis_engine_get_active_layer() >= 0);
        *suppressed_out = layerless;
    }
}

static void sync_engine_and_prepare_event_locked(bool *emit_out,
                                                 bool *ime_on_out,
                                                 bool *suppressed_out) {
    bool ime_on = false;
    bool suppressed = false;
    active_effective_state_locked(&ime_on, &suppressed);
    chordis_engine_set_sync_state(ime_on, suppressed);

    bool changed = !last_emitted_valid ||
                   last_emitted_ime_on != ime_on ||
                   last_emitted_layer_suppressed != suppressed;
    if (changed) {
        last_emitted_valid = true;
        last_emitted_ime_on = ime_on;
        last_emitted_layer_suppressed = suppressed;
    }
    *emit_out = changed;
    *ime_on_out = ime_on;
    *suppressed_out = suppressed;
}

static void emit_ime_state_changed_unlocked(bool emit, bool ime_on,
                                            bool layer_suppressed) {
    if (!emit) {
        return;
    }
#ifdef CHORDIS_HOST_TEST
    if (test_ime_event_cb != NULL) {
        test_ime_event_cb(ime_on, layer_suppressed);
    }
#else
    raise_zmk_chordis_ime_state_changed((struct zmk_chordis_ime_state_changed){
        .ime_on = ime_on,
        .layer_suppressed = layer_suppressed,
    });
#endif
}

static void format_ack_locked(struct chordis_sync_endpoint sender,
                              uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    uint8_t flags = 0;
    bool ime_on = false;
    bool suppressed = false;
    active_effective_state_locked(&ime_on, &suppressed);

    if (endpoints_equal(sender, sync_active_ep)) {
        flags |= CHORDIS_SYNC_FLAG_ME;
    }
    if (chordis_is_pt_word_active()) {
        flags |= CHORDIS_SYNC_FLAG_PT_WORD;
    }
    if (chordis_engine_is_pending_off()) {
        flags |= CHORDIS_SYNC_FLAG_PENDING_OFF;
    }
    if (ime_on) {
        flags |= CHORDIS_SYNC_FLAG_IME_ON;
    }
    if (suppressed) {
        flags |= CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED;
    }

    memset(rsp, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    rsp[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    rsp[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    rsp[2] = CHORDIS_HOST_SYNC_VERSION;
    rsp[3] = CHORDIS_SYNC_RSP_ACK;
    rsp[4] = chordis_engine_get_active_layer() >= 0 ? 1 : 0;
    rsp[5] = flags;
    rsp[6] = encode_sender(sender);
    rsp[7] = 0x00;
}

void chordis_host_sync_format_err(
    uint8_t err_code, struct chordis_sync_endpoint sender,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    memset(rsp, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    rsp[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    rsp[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    rsp[2] = CHORDIS_HOST_SYNC_VERSION;
    rsp[3] = CHORDIS_SYNC_RSP_ERR;
    rsp[4] = chordis_engine_get_active_layer() >= 0 ? 1 : 0;
    rsp[5] = err_code;
    rsp[6] = encode_sender(sender);
    rsp[7] = 0x00;
}

static void on_local_mode_change(bool active) {
    bool emit = false, ime_on = false, suppressed = false;

    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(sync_active_ep);
    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        sync_slots[slot_idx].ime_on = active;
    }
    sync_engine_and_prepare_event_locked(&emit, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, ime_on, suppressed);
}

void chordis_host_sync_init(int target_layer) {
    SYNC_LOCK();
    sync_target_layer = target_layer;
#if defined(CONFIG_ZMK_BLE) && !defined(CONFIG_ZMK_USB)
    sync_active_ep = chordis_sync_ep_ble(-1);
#else
    sync_active_ep = chordis_sync_ep_usb();
#endif
    memset(sync_slots, 0, sizeof(sync_slots));
    last_emitted_valid = true;
    last_emitted_ime_on = (chordis_engine_get_active_layer() >= 0);
    last_emitted_layer_suppressed = (target_layer <= 0);
    chordis_engine_set_sync_state(last_emitted_ime_on,
                                  last_emitted_layer_suppressed);
    SYNC_UNLOCK();

    chordis_register_local_mode_change_cb(on_local_mode_change);
}

void chordis_host_sync_set_initial_endpoint(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    sync_active_ep = ep;
    SYNC_UNLOCK();
}

void chordis_host_sync_set_active_endpoint(struct chordis_sync_endpoint ep,
                                           int64_t timestamp) {
    bool emit = false, ime_on = false, suppressed = false;

    SYNC_LOCK();
    sync_active_ep = ep;

    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    if (sync_target_layer > 0) {
        int slot_idx = endpoint_to_slot(ep);
        if (slot_idx >= 0 && sync_slots[slot_idx].helper_known &&
            sync_slots[slot_idx].ime_on && !sync_slots[slot_idx].suppress_layer) {
            chordis_engine_sync_activate(sync_target_layer);
        } else {
            chordis_engine_sync_deactivate(sync_target_layer, timestamp);
        }
    }

    sync_engine_and_prepare_event_locked(&emit, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, ime_on, suppressed);
}

void chordis_host_sync_on_disconnect(struct chordis_sync_endpoint ep) {
    bool emit = false, ime_on = false, suppressed = false;

    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    if (slot_idx >= 0) {
        sync_slots[slot_idx].helper_known = false;
        sync_slots[slot_idx].ime_on = false;
        sync_slots[slot_idx].suppress_layer = false;
    }
    sync_engine_and_prepare_event_locked(&emit, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, ime_on, suppressed);
}

void chordis_host_sync_handle_packet(
    const uint8_t *req, size_t req_len,
    struct chordis_sync_endpoint sender, int64_t timestamp,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    if (req == NULL || req_len != CHORDIS_HOST_SYNC_REPORT_SIZE ||
        req[0] != CHORDIS_HOST_SYNC_MAGIC_0 ||
        req[1] != CHORDIS_HOST_SYNC_MAGIC_1 ||
        req[2] != CHORDIS_HOST_SYNC_VERSION) {
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_HEADER, sender, rsp);
        return;
    }

    uint8_t cmd = req[3];
    uint8_t state = req[4];
    uint8_t req_flags = req[5];
    bool emit = false, emit_ime_on = false, emit_suppressed = false;

    SYNC_LOCK();

    switch (cmd) {
    case CHORDIS_SYNC_CMD_QUERY:
        /* Pure read-only probe: never alters helper_known, ime_on, or layer. */
        format_ack_locked(sender, rsp);
        break;

    case CHORDIS_SYNC_CMD_IME: {
        if (state > 1) {
            SYNC_UNLOCK();
            chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_CMD, sender, rsp);
            return;
        }
        int slot_idx = endpoint_to_slot(sender);
        if (slot_idx >= 0) {
            bool ime_on = (state != 0);
            bool suppress_layer =
                (req_flags & CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER) != 0;
            sync_slots[slot_idx].helper_known = true;
            sync_slots[slot_idx].ime_on = ime_on;
            sync_slots[slot_idx].suppress_layer = suppress_layer;

            if (endpoints_equal(sender, sync_active_ep)) {
                if (sync_target_layer > 0) {
                    if (ime_on && !suppress_layer) {
                        chordis_engine_sync_activate(sync_target_layer);
                    } else {
                        chordis_engine_sync_deactivate(sync_target_layer,
                                                       timestamp);
                    }
                }
                sync_engine_and_prepare_event_locked(&emit, &emit_ime_on,
                                                     &emit_suppressed);
            }
        }
        format_ack_locked(sender, rsp);
        break;
    }

    case CHORDIS_SYNC_CMD_BYE: {
        int slot_idx = endpoint_to_slot(sender);
        if (slot_idx >= 0) {
            sync_slots[slot_idx].helper_known = false;
            sync_slots[slot_idx].ime_on = false;
            sync_slots[slot_idx].suppress_layer = false;
        }
        sync_engine_and_prepare_event_locked(&emit, &emit_ime_on,
                                             &emit_suppressed);
        format_ack_locked(sender, rsp);
        break;
    }

    default:
        SYNC_UNLOCK();
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_CMD, sender, rsp);
        return;
    }

    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, emit_ime_on, emit_suppressed);
}

bool chordis_host_sync_is_helper_known(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    bool known = (slot_idx >= 0) && sync_slots[slot_idx].helper_known;
    SYNC_UNLOCK();
    return known;
}

bool chordis_host_sync_is_ime_on(void) {
    bool ime_on = false;
    bool suppressed = false;
    SYNC_LOCK();
    active_effective_state_locked(&ime_on, &suppressed);
    SYNC_UNLOCK();
    return ime_on;
}

bool chordis_host_sync_is_layer_suppressed(void) {
    bool ime_on = false;
    bool suppressed = false;
    SYNC_LOCK();
    active_effective_state_locked(&ime_on, &suppressed);
    SYNC_UNLOCK();
    return suppressed;
}
