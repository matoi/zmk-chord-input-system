/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host Input Source Sync core (protocol v4, minimal bidirectional 20-byte
 * binary protocol). Transport-agnostic: shared between the ZMK USB/BLE vendor
 * HID transport and host unit tests. Uses the unified per-endpoint input source
 * profile registry (<zmk-chordis/sources.h>).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zmk-chordis/endpoints.h>
#include <zmk-chordis/sources.h>

/* ── 20-byte fixed binary protocol constants (v4) ────────── */

#define CHORDIS_HOST_SYNC_REPORT_SIZE 20

#define CHORDIS_HOST_SYNC_USAGE_PAGE 0xFF9C
#define CHORDIS_HOST_SYNC_USAGE      0x01

#define CHORDIS_HOST_SYNC_MAGIC_0 0x43 /* 'C' */
#define CHORDIS_HOST_SYNC_MAGIC_1 0x53 /* 'S' */
#define CHORDIS_HOST_SYNC_VERSION 0x04

#ifndef CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS
#define CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS 500
#endif

/* Reserved IDs */
#define CHORDIS_SYNC_SOURCE_UNMAPPED CHORDIS_SOURCE_UNMAPPED
#define CHORDIS_SYNC_PROFILE_NONE    CHORDIS_PROFILE_NONE

/* Profile label chunking for CMD_GET_PROFILE / RSP_PROFILE */
#define CHORDIS_SYNC_PROFILE_CHUNK_SIZE 12
#define CHORDIS_SYNC_PROFILE_MAX_CHUNKS 2

/* Host -> Keyboard command types (byte 3) */
#define CHORDIS_SYNC_CMD_QUERY       0x01
#define CHORDIS_SYNC_CMD_SOURCE      0x02
#define CHORDIS_SYNC_CMD_BYE         0x03
#define CHORDIS_SYNC_CMD_SET_PROFILE 0x04
#define CHORDIS_SYNC_CMD_GET_PROFILE 0x05
#define CHORDIS_SYNC_CMD_TRACE_CTL   0x06

/* Host -> Keyboard SOURCE request flags (byte 5) */
#define CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER (1u << 0)

/* Host -> Keyboard TRACE_CTL flags (byte 4) and category mask (byte 5) */
#define CHORDIS_SYNC_TRACE_CTL_ENABLE    (1u << 0)
#define CHORDIS_SYNC_TRACE_CTL_ANONYMIZE (1u << 1)
#define CHORDIS_SYNC_TRACE_CTL_VALID_MASK \
    (CHORDIS_SYNC_TRACE_CTL_ENABLE | CHORDIS_SYNC_TRACE_CTL_ANONYMIZE)

#define CHORDIS_SYNC_TRACE_CAT_COMBO (1u << 0)
#define CHORDIS_SYNC_TRACE_CAT_THUMB (1u << 1)
#define CHORDIS_SYNC_TRACE_CAT_HT    (1u << 2)
#define CHORDIS_SYNC_TRACE_CAT_ALL \
    (CHORDIS_SYNC_TRACE_CAT_COMBO | CHORDIS_SYNC_TRACE_CAT_THUMB | CHORDIS_SYNC_TRACE_CAT_HT)

#define CHORDIS_SYNC_TRACE_DEFAULT_LEASE_SEC 60u

/* Keyboard -> Host report types (byte 3) */
#define CHORDIS_SYNC_RSP_ACK     0x01
#define CHORDIS_SYNC_RSP_EVT     0x02
#define CHORDIS_SYNC_RSP_PROFILE 0x03
#define CHORDIS_SYNC_RSP_TRACE   0x04
#define CHORDIS_SYNC_RSP_ERR     0xFF

/* ACK / EVT shared flags (byte 5) */
#define CHORDIS_SYNC_FLAG_ME                 (1u << 0)
#define CHORDIS_SYNC_FLAG_PT_WORD            (1u << 1)
#define CHORDIS_SYNC_FLAG_PENDING_OFF        (1u << 2)
#define CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED   (1u << 3)
#define CHORDIS_SYNC_FLAG_SOURCE_REGISTERED  (1u << 4)
#define CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS   (1u << 5)
#define CHORDIS_SYNC_FLAG_SYNC_REQ           (1u << 6) /* EVT: request unconditional SOURCE reply */
#define CHORDIS_SYNC_FLAG_LAYER_MODE_CHANGED (1u << 7) /* EVT: local &cdis_layer changed suppress */

/* ACK / EVT extended flags (byte 10) */
#define CHORDIS_SYNC_FLAG2_PROFILE_CHANGED     (1u << 0) /* EVT: local &cdis_prof changed profile */
#define CHORDIS_SYNC_FLAG2_PROFILE_IS_OVERRIDE (1u << 1) /* sender slot overrides DT default profile */
#define CHORDIS_SYNC_FLAG2_CAP_TRACE           (1u << 2) /* firmware supports CMD_TRACE_CTL / RSP_TRACE */
#define CHORDIS_SYNC_FLAG2_TRACE_ACTIVE        (1u << 3) /* timing trace active for sender slot */

/* RSP_PROFILE flags (byte 6) */
#define CHORDIS_SYNC_PROF_FLAG_IS_DEFAULT          (1u << 0)
#define CHORDIS_SYNC_PROF_FLAG_SUPPRESS_DEFAULT    (1u << 1)
#define CHORDIS_SYNC_PROF_FLAG_HAS_ANY_LAYER       (1u << 2)
#define CHORDIS_SYNC_PROF_FLAG_IS_ENDPOINT_DEFAULT (1u << 3)
#define CHORDIS_SYNC_PROF_FLAG_IS_ACTIVE           (1u << 4)
#define CHORDIS_SYNC_PROF_FLAG_HAS_MORE            (1u << 5)
#define CHORDIS_SYNC_PROF_FLAG_CHUNK_1             (1u << 6)

/* ERR codes (byte 5) */
#define CHORDIS_SYNC_ERR_BAD_HEADER 0x01
#define CHORDIS_SYNC_ERR_BAD_CMD    0x02
#define CHORDIS_SYNC_ERR_BUSY       0x03
#define CHORDIS_SYNC_ERR_BAD_ARG    0x04

/* Sender encoding (byte 6) — matches CDIS_EP_* */
#define CHORDIS_SYNC_SENDER_USB      CDIS_EP_USB
#define CHORDIS_SYNC_SENDER_BLE_BASE CDIS_EP_BLE_BASE /* 0x10..0x1F = BLE profile 0..15 */
#define CHORDIS_SYNC_SENDER_UNKNOWN  CDIS_EP_UNKNOWN

#define CHORDIS_SYNC_MAX_BLE_PROFILES CDIS_EP_MAX_BLE_PROFILES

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

/* ── Transport outbound EVT callback ──────────────────────── */

/**
 * Callback registered by the USB/BLE HID transport (or host unit tests) to send
 * an unsolicited 8-byte Keyboard -> Host EVT Input Report to `target`.
 * Invoked outside host_sync_mutex.
 */
typedef void (*chordis_host_sync_send_evt_cb_t)(
    struct chordis_sync_endpoint target,
    const uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE]);

void chordis_host_sync_register_send_evt_cb(chordis_host_sync_send_evt_cb_t cb);

/* ── Public API ───────────────────────────────────────────── */

/**
 * Initialise the host sync core using the unified per-endpoint input source
 * profile registry (<zmk-chordis/sources.h>). Registers local change callbacks
 * with chordis_engine.
 */
void chordis_host_sync_init(void);

/**
 * Set the initial active endpoint at boot without triggering a layer reset.
 */
void chordis_host_sync_set_initial_endpoint(struct chordis_sync_endpoint ep);

/**
 * Handle an active output endpoint change (zmk_endpoint_changed).
 * Updates the active profile, cancels any armed liveness probe, clears
 * pending_off, silently deactivates &cdis_pt_word, and either applies the
 * target host's remembered source_id & suppress_layer (if helper_known, plus
 * an on-demand EVT(SYNC_REQ) liveness probe) or resets to source_id 0 with the
 * target slot's local suppress_layer.
 */
void chordis_host_sync_set_active_endpoint(struct chordis_sync_endpoint ep,
                                           int64_t timestamp);

/**
 * Handle a USB or BLE host disconnect: cancels any probe for that slot and
 * resets helper_known, source_id, and suppress_layer (to profile default).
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
 * endpoint (either via slot suppress_layer or a profile with no mapped layers).
 */
bool chordis_host_sync_is_layer_suppressed(void);
