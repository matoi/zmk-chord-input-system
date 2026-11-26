/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host IME Sync core (S2 unidirectional 8-byte binary protocol).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/passthrough_state.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define CHORDIS_SYNC_SLOT_USB      0
#define CHORDIS_SYNC_SLOT_BLE(idx) (1 + (idx))
#define CHORDIS_SYNC_SLOT_COUNT    (1 + CHORDIS_SYNC_MAX_BLE_PROFILES)

struct chordis_sync_slot {
    bool helper_known;
    bool ime_on;
};

static K_MUTEX_DEFINE(host_sync_mutex);

#define SYNC_LOCK()   k_mutex_lock(&host_sync_mutex, K_FOREVER)
#define SYNC_UNLOCK() k_mutex_unlock(&host_sync_mutex)

static int sync_target_layer = -1;
static struct chordis_sync_endpoint sync_active_ep = {.ble = false, .profile = -1};
static struct chordis_sync_slot sync_slots[CHORDIS_SYNC_SLOT_COUNT];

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

static void format_ack_locked(struct chordis_sync_endpoint sender,
                              uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    uint8_t flags = 0;

    if (endpoints_equal(sender, sync_active_ep)) {
        flags |= CHORDIS_SYNC_FLAG_ME;
    }
    if (chordis_is_pt_word_active()) {
        flags |= CHORDIS_SYNC_FLAG_PT_WORD;
    }
    if (chordis_engine_is_pending_off()) {
        flags |= CHORDIS_SYNC_FLAG_PENDING_OFF;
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
    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(sync_active_ep);
    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        sync_slots[slot_idx].ime_on = active;
    }
    SYNC_UNLOCK();
}

void chordis_host_sync_init(int target_layer) {
    SYNC_LOCK();
    sync_target_layer = target_layer;
    sync_active_ep = chordis_sync_ep_usb();
    memset(sync_slots, 0, sizeof(sync_slots));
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
    SYNC_LOCK();
    sync_active_ep = ep;

    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    if (sync_target_layer > 0) {
        int slot_idx = endpoint_to_slot(ep);
        if (slot_idx >= 0 && sync_slots[slot_idx].helper_known &&
            sync_slots[slot_idx].ime_on) {
            chordis_engine_sync_activate(sync_target_layer);
        } else {
            chordis_engine_sync_deactivate(sync_target_layer, timestamp);
        }
    }
    SYNC_UNLOCK();
}

void chordis_host_sync_on_disconnect(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    if (slot_idx >= 0) {
        sync_slots[slot_idx].helper_known = false;
        sync_slots[slot_idx].ime_on = false;
    }
    SYNC_UNLOCK();
}

void chordis_host_sync_handle_packet(
    const uint8_t *req, size_t req_len,
    struct chordis_sync_endpoint sender, int64_t timestamp,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    if (req == NULL || req_len < CHORDIS_HOST_SYNC_REPORT_SIZE ||
        req[0] != CHORDIS_HOST_SYNC_MAGIC_0 ||
        req[1] != CHORDIS_HOST_SYNC_MAGIC_1 ||
        req[2] != CHORDIS_HOST_SYNC_VERSION) {
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_HEADER, sender, rsp);
        return;
    }

    uint8_t cmd = req[3];
    uint8_t state = req[4];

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
            sync_slots[slot_idx].helper_known = true;
            sync_slots[slot_idx].ime_on = ime_on;

            if (sync_target_layer > 0 &&
                endpoints_equal(sender, sync_active_ep)) {
                if (ime_on) {
                    chordis_engine_sync_activate(sync_target_layer);
                } else {
                    chordis_engine_sync_deactivate(sync_target_layer, timestamp);
                }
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
        }
        format_ack_locked(sender, rsp);
        break;
    }

    default:
        SYNC_UNLOCK();
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_CMD, sender, rsp);
        return;
    }

    SYNC_UNLOCK();
}

bool chordis_host_sync_is_helper_known(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    bool known = (slot_idx >= 0) && sync_slots[slot_idx].helper_known;
    SYNC_UNLOCK();
    return known;
}
