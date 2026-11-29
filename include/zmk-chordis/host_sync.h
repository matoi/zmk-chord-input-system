/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host Input Source Sync core (protocol v2, S2 unidirectional 8-byte binary protocol).
 * Transport-agnostic: shared between the ZMK USB/BLE vendor HID transport
 * and host unit tests. Uses the unified input source registry (<zmk-chordis/sources.h>).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zmk-chordis/sources.h>

/* ── 8-byte fixed binary protocol constants (v2) ─────────── */

#define CHORDIS_HOST_SYNC_REPORT_SIZE 8

#define CHORDIS_HOST_SYNC_USAGE_PAGE 0xFF9C
#define CHORDIS_HOST_SYNC_USAGE      0x01

#define CHORDIS_HOST_SYNC_MAGIC_0 0x43 /* 'C' */
#define CHORDIS_HOST_SYNC_MAGIC_1 0x53 /* 'S' */
#define CHORDIS_HOST_SYNC_VERSION 0x02

/* Reserved source_id indicating an unmapped OS input source */
#define CHORDIS_SYNC_SOURCE_UNMAPPED CHORDIS_SOURCE_UNMAPPED

/* Host -> Keyboard command types (byte 3) */
#define CHORDIS_SYNC_CMD_QUERY  0x01
#define CHORDIS_SYNC_CMD_SOURCE 0x02
#define CHORDIS_SYNC_CMD_BYE    0x03

/* Host -> Keyboard SOURCE request flags (byte 5) */
#define CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER (1u << 0)

/* Keyboard -> Host response types (byte 3) */
#define CHORDIS_SYNC_RSP_ACK 0x01
#define CHORDIS_SYNC_RSP_ERR 0xFF

/* ACK flags (byte 5) */
#define CHORDIS_SYNC_FLAG_ME                (1u << 0)
#define CHORDIS_SYNC_FLAG_PT_WORD           (1u << 1)
#define CHORDIS_SYNC_FLAG_PENDING_OFF       (1u << 2)
#define CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED  (1u << 3)
#define CHORDIS_SYNC_FLAG_SOURCE_REGISTERED (1u << 4)
#define CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS  (1u << 5)

/* ERR codes (byte 5) */
#define CHORDIS_SYNC_ERR_BAD_HEADER 0x01
#define CHORDIS_SYNC_ERR_BAD_CMD    0x02
#define CHORDIS_SYNC_ERR_BUSY       0x03

/* Sender encoding (byte 6) */
#define CHORDIS_SYNC_SENDER_USB      0x00
#define CHORDIS_SYNC_SENDER_BLE_BASE 0x10 /* 0x10..0x1F = BLE profile 0..15 */
#define CHORDIS_SYNC_SENDER_UNKNOWN  0xFF

#define CHORDIS_SYNC_MAX_BLE_PROFILES 16

/* ── Endpoint descriptor ──────────────────────────────────── */

struct chordis_sync_endpoint {
    bool ble;    /* false = USB, true = BLE */
    int profile; /* BLE only: 0..15, or -1 if unknown */
};

static inline struct chordis_sync_endpoint chordis_sync_ep_usb(void) {
    return (struct chordis_sync_endpoint){.ble = false, .profile = -1};
}

static inline struct chordis_sync_endpoint chordis_sync_ep_ble(int profile) {
    return (struct chordis_sync_endpoint){.ble = true, .profile = profile};
}

/* ── Public API ───────────────────────────────────────────── */

/**
 * Initialise the host sync core using the unified input source registry
 * (<zmk-chordis/sources.h>). Registers the local source-change callback with
 * chordis_engine.
 */
void chordis_host_sync_init(void);

/**
 * Set the initial active endpoint at boot without triggering a layer reset.
 */
void chordis_host_sync_set_initial_endpoint(struct chordis_sync_endpoint ep);

/**
 * Handle an active output endpoint change (zmk_endpoint_changed).
 * Clears pending_off, silently deactivates &cdis_pt_word, and either applies
 * the target host's remembered source_id & suppress_layer (if helper_known)
 * or resets to source_id 0 (default layer).
 */
void chordis_host_sync_set_active_endpoint(struct chordis_sync_endpoint ep,
                                           int64_t timestamp);

/**
 * Handle a USB or BLE host disconnect: clears helper_known for that slot.
 */
void chordis_host_sync_on_disconnect(struct chordis_sync_endpoint ep);

/**
 * Process one 8-byte Host -> Keyboard packet and write the 8-byte response.
 * Always produces either ACK or ERR (1 req = 1 resp).
 */
void chordis_host_sync_handle_packet(
    const uint8_t *req, size_t req_len,
    struct chordis_sync_endpoint sender, int64_t timestamp,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]);

/**
 * Format an 8-byte ERR packet (e.g. CHORDIS_SYNC_ERR_BUSY on queue overflow).
 */
void chordis_host_sync_format_err(
    uint8_t err_code, struct chordis_sync_endpoint sender,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]);

/**
 * Query whether a helper is currently known on the given endpoint slot.
 */
bool chordis_host_sync_is_helper_known(struct chordis_sync_endpoint ep);

/**
 * Query the keyboard's active logical input source ID
 * (`0..=254`, or `CHORDIS_SYNC_SOURCE_UNMAPPED`).
 */
uint8_t chordis_host_sync_get_source_id(void);

/**
 * Query whether the active logical input source is a non-default mapped source
 * (`source_id != 0 && source_id != CHORDIS_SYNC_SOURCE_UNMAPPED`).
 */
bool chordis_host_sync_is_ime_on(void);

/**
 * Query whether layer activation is currently suppressed on the active
 * endpoint (either via host SUPPRESS_LAYER flag or a build with no mapped layers).
 */
bool chordis_host_sync_is_layer_suppressed(void);

#ifdef CHORDIS_HOST_TEST
typedef void (*chordis_ime_state_event_cb_t)(uint8_t source_id, bool ime_on,
                                             bool layer_suppressed);
void chordis_host_sync_register_ime_event_cb_for_test(
    chordis_ime_state_event_cb_t cb);
#endif
