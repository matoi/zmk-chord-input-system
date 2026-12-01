/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Host Input Source Sync core (protocol v3, minimal bidirectional 8-byte
 * binary protocol). Uses the unified per-endpoint input source profile registry
 * (<zmk-chordis/sources.h>) so local &cdis_src, &cdis_layer, and host OS sync
 * share a single profile table and per-slot suppress_layer state.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/sources.h>
#ifndef CHORDIS_HOST_TEST
#include <zmk-chordis/events/ime_state_changed.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#ifndef CHORDIS_HOST_TEST
ZMK_EVENT_IMPL(zmk_chordis_ime_state_changed);
#endif

#define CHORDIS_SYNC_SLOT_USB      CDIS_EP_SLOT_USB
#define CHORDIS_SYNC_SLOT_BLE(idx) CDIS_EP_SLOT_BLE(idx)
#define CHORDIS_SYNC_SLOT_COUNT    CDIS_EP_SLOT_COUNT

struct chordis_sync_slot {
    bool helper_known;
    uint8_t source_id;
};

enum chordis_probe_origin {
    CHORDIS_PROBE_NONE = 0,
    CHORDIS_PROBE_LOCAL_SRC,
    CHORDIS_PROBE_LOCAL_LAYER,
    CHORDIS_PROBE_ENDPOINT,
};

static K_MUTEX_DEFINE(host_sync_mutex);

#define SYNC_LOCK()   k_mutex_lock(&host_sync_mutex, K_FOREVER)
#define SYNC_UNLOCK() k_mutex_unlock(&host_sync_mutex)

static struct chordis_sync_endpoint sync_active_ep = {.ble = false, .profile = -1};
static struct chordis_sync_slot sync_slots[CHORDIS_SYNC_SLOT_COUNT];

static chordis_host_sync_send_evt_cb_t send_evt_cb;

static struct k_work_delayable probe_timeout_work;
static bool probe_work_initialized;
static int probe_slot = -1;
static enum chordis_probe_origin probe_origin = CHORDIS_PROBE_NONE;
static uint8_t probe_source_id;
static bool probe_layer_suppress;

static bool last_emitted_valid;
static uint8_t last_emitted_source_id;
static bool last_emitted_ime_on;
static bool last_emitted_layer_suppressed;

#ifdef CHORDIS_HOST_TEST
static chordis_ime_state_event_cb_t test_ime_event_cb;

void chordis_host_sync_register_ime_event_cb_for_test(
    chordis_ime_state_event_cb_t cb) {
    test_ime_event_cb = cb;
}
#endif

void chordis_host_sync_register_send_evt_cb(chordis_host_sync_send_evt_cb_t cb) {
    SYNC_LOCK();
    send_evt_cb = cb;
    SYNC_UNLOCK();
}

static void dispatch_evt_unlocked(struct chordis_sync_endpoint target,
                                  const uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    chordis_host_sync_send_evt_cb_t cb;
    SYNC_LOCK();
    cb = send_evt_cb;
    SYNC_UNLOCK();
    if (cb != NULL) {
        cb(target, evt);
    }
}

static bool source_id_is_ime_on(uint8_t source_id) {
    return source_id != 0 && source_id != CHORDIS_SYNC_SOURCE_UNMAPPED;
}

static int endpoint_to_slot(struct chordis_sync_endpoint ep) {
    if (!ep.ble) {
        return CHORDIS_SYNC_SLOT_USB;
    }
    if (ep.profile >= 0 && ep.profile < CHORDIS_SYNC_MAX_BLE_PROFILES) {
        return CHORDIS_SYNC_SLOT_BLE(ep.profile);
    }
    return -1;
}

static struct chordis_sync_endpoint slot_to_endpoint(int slot_idx) {
    if (slot_idx == CHORDIS_SYNC_SLOT_USB) {
        return chordis_sync_ep_usb();
    }
    if (slot_idx > CHORDIS_SYNC_SLOT_USB && slot_idx < CHORDIS_SYNC_SLOT_COUNT) {
        return chordis_sync_ep_ble(slot_idx - 1);
    }
    return chordis_sync_ep_ble(-1);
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

static void cancel_probe_locked(void) {
    probe_origin = CHORDIS_PROBE_NONE;
    probe_slot = -1;
    if (probe_work_initialized) {
        k_work_cancel_delayable(&probe_timeout_work);
    }
}

static void apply_source_layer_locked(uint8_t source_id, bool suppress_layer,
                                      int64_t timestamp) {
    int target_layer = 0;
    if (!suppress_layer) {
        int mapped = chordis_source_layer_for_id(source_id);
        if (mapped > 0) {
            target_layer = mapped;
        }
    }
    (void)chordis_engine_sync_switch_layer(target_layer, timestamp);
}

static void active_effective_state_locked(uint8_t *source_id_out,
                                          bool *ime_on_out,
                                          bool *suppressed_out) {
    int slot_idx = endpoint_to_slot(sync_active_ep);
    bool layerless = !chordis_sources_has_any_layer();
    bool slot_suppressed = chordis_slot_get_suppress_layer(slot_idx);
    bool suppressed = layerless || slot_suppressed;
    uint8_t source_id;

    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        source_id = sync_slots[slot_idx].source_id;
    } else {
        int active_layer = chordis_engine_get_active_layer();
        uint8_t cur = chordis_get_current_source_id();
        if (active_layer > 0) {
            if (chordis_source_layer_for_id(cur) == active_layer) {
                source_id = cur;
            } else {
                source_id = chordis_source_id_for_layer(active_layer);
            }
        } else if (suppressed) {
            /* Preserve logical source_id while layer activation is suppressed
             * so &cdis_layer ENABLE can restore its mapped layer. */
            source_id = cur;
        } else if (chordis_source_layer_for_id(cur) == 0) {
            source_id = cur;
        } else {
            source_id = 0;
        }
    }

    *source_id_out = source_id;
    *ime_on_out = source_id_is_ime_on(source_id);
    *suppressed_out = suppressed;
}

static void sync_engine_and_prepare_event_locked(bool *emit_out,
                                                 uint8_t *source_id_out,
                                                 bool *ime_on_out,
                                                 bool *suppressed_out) {
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    chordis_set_current_source_id(source_id);
    chordis_engine_set_sync_state(ime_on, suppressed);

    bool changed = !last_emitted_valid ||
                   last_emitted_source_id != source_id ||
                   last_emitted_ime_on != ime_on ||
                   last_emitted_layer_suppressed != suppressed;
    if (changed) {
        last_emitted_valid = true;
        last_emitted_source_id = source_id;
        last_emitted_ime_on = ime_on;
        last_emitted_layer_suppressed = suppressed;
    }
    *emit_out = changed;
    *source_id_out = source_id;
    *ime_on_out = ime_on;
    *suppressed_out = suppressed;
}

static void emit_ime_state_changed_unlocked(bool emit, uint8_t source_id,
                                            bool ime_on,
                                            bool layer_suppressed) {
    if (!emit) {
        return;
    }
#ifdef CHORDIS_HOST_TEST
    if (test_ime_event_cb != NULL) {
        test_ime_event_cb(source_id, ime_on, layer_suppressed);
    }
#else
    raise_zmk_chordis_ime_state_changed((struct zmk_chordis_ime_state_changed){
        .source_id = source_id,
        .ime_on = ime_on,
        .layer_suppressed = layer_suppressed,
    });
#endif
}

static void format_report_locked(uint8_t rsp_type,
                                 struct chordis_sync_endpoint sender,
                                 uint8_t extra_flags,
                                 uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    uint8_t flags = extra_flags;
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    (void)ime_on;

    bool has_layers = chordis_sources_has_any_layer();
    bool source_registered =
        (source_id == 0) ||
        (source_id != CHORDIS_SYNC_SOURCE_UNMAPPED && chordis_source_find(source_id) != NULL);
    int active_layer = chordis_engine_get_active_layer();

    if (endpoints_equal(sender, sync_active_ep)) {
        flags |= CHORDIS_SYNC_FLAG_ME;
    }
    if (chordis_is_pt_word_active()) {
        flags |= CHORDIS_SYNC_FLAG_PT_WORD;
    }
    if (chordis_engine_is_pending_off()) {
        flags |= CHORDIS_SYNC_FLAG_PENDING_OFF;
    }
    if (suppressed) {
        flags |= CHORDIS_SYNC_FLAG_LAYER_SUPPRESSED;
    }
    if (source_registered) {
        flags |= CHORDIS_SYNC_FLAG_SOURCE_REGISTERED;
    }
    if (!has_layers) {
        flags |= CHORDIS_SYNC_FLAG_NO_SOURCE_LAYERS;
    }

    memset(rsp, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    rsp[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    rsp[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    rsp[2] = CHORDIS_HOST_SYNC_VERSION;
    rsp[3] = rsp_type;
    rsp[4] = source_id;
    rsp[5] = flags;
    rsp[6] = encode_sender(sender);
    rsp[7] = (active_layer > 0 && active_layer < 255) ? (uint8_t)active_layer : 0x00;
}

static void format_ack_locked(struct chordis_sync_endpoint sender,
                              uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    format_report_locked(CHORDIS_SYNC_RSP_ACK, sender, 0, rsp);
}

static void probe_timeout_work_handler(struct k_work *work) {
    (void)work;
    bool emit = false, ime_on = false, suppressed = false;
    uint8_t source_id = 0;

    SYNC_LOCK();
    if (probe_origin == CHORDIS_PROBE_NONE || probe_slot < 0 ||
        probe_slot >= CHORDIS_SYNC_SLOT_COUNT || !sync_slots[probe_slot].helper_known) {
        probe_origin = CHORDIS_PROBE_NONE;
        probe_slot = -1;
        SYNC_UNLOCK();
        return;
    }

    int slot_idx = probe_slot;
    enum chordis_probe_origin origin = probe_origin;
    uint8_t req_sid = probe_source_id;
    bool req_suppress = probe_layer_suppress;

    probe_origin = CHORDIS_PROBE_NONE;
    probe_slot = -1;

    LOG_WRN("host-sync: bridge liveness probe timed out on slot %d (origin=%d); "
            "falling back to standalone mode",
            slot_idx, (int)origin);

    sync_slots[slot_idx].helper_known = false;
    sync_slots[slot_idx].source_id = 0;

    bool is_active = (slot_idx == endpoint_to_slot(sync_active_ep));
    int64_t now = k_uptime_get();

    switch (origin) {
    case CHORDIS_PROBE_LOCAL_SRC:
        chordis_slot_reset_suppress_layer(slot_idx);
        if (is_active) {
            bool eff_sup = chordis_active_is_layer_suppressed();
            chordis_set_current_source_id(req_sid);
            apply_source_layer_locked(req_sid, eff_sup, now);
        }
        break;

    case CHORDIS_PROBE_LOCAL_LAYER:
        /* Preserve the user's explicit &cdis_layer selection rather than
         * snapping back to DTS default 500 ms later. */
        chordis_slot_set_suppress_layer(slot_idx, req_suppress);
        break;

    case CHORDIS_PROBE_ENDPOINT:
    default:
        chordis_slot_reset_suppress_layer(slot_idx);
        if (is_active) {
            chordis_set_current_source_id(0);
            apply_source_layer_locked(0, false, now);
        }
        break;
    }

    sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, source_id, ime_on, suppressed);
}

static void arm_probe_locked(int slot_idx, enum chordis_probe_origin origin,
                             uint8_t req_sid, bool req_suppress,
                             uint8_t evt_extra_flags,
                             uint8_t evt_out[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    if (!probe_work_initialized) {
        k_work_init_delayable(&probe_timeout_work, probe_timeout_work_handler);
        probe_work_initialized = true;
    }
    probe_slot = slot_idx;
    probe_origin = origin;
    probe_source_id = req_sid;
    probe_layer_suppress = req_suppress;

    struct chordis_sync_endpoint target = slot_to_endpoint(slot_idx);
    format_report_locked(CHORDIS_SYNC_RSP_EVT, target, evt_extra_flags, evt_out);
    k_work_reschedule(&probe_timeout_work,
                      K_MSEC(CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS));
}

void chordis_host_sync_format_err(
    uint8_t err_code, struct chordis_sync_endpoint sender,
    uint8_t rsp[CHORDIS_HOST_SYNC_REPORT_SIZE]) {
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;

    SYNC_LOCK();
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();
    (void)ime_on;
    (void)suppressed;

    memset(rsp, 0, CHORDIS_HOST_SYNC_REPORT_SIZE);
    rsp[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    rsp[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    rsp[2] = CHORDIS_HOST_SYNC_VERSION;
    rsp[3] = CHORDIS_SYNC_RSP_ERR;
    rsp[4] = source_id;
    rsp[5] = err_code;
    rsp[6] = encode_sender(sender);
    rsp[7] = 0x00;
}

static void on_local_source_change(uint8_t new_source_id) {
    bool emit = false, ime_on = false, suppressed = false;
    uint8_t source_id = 0;

    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(sync_active_ep);
    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        sync_slots[slot_idx].source_id = new_source_id;
    }
    sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, source_id, ime_on, suppressed);
}

static void on_local_src_pressed(uint8_t new_source_id, int64_t timestamp) {
    (void)timestamp;
    bool send_evt = false;
    struct chordis_sync_endpoint target = sync_active_ep;
    uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE];

    SYNC_LOCK();
    target = sync_active_ep;
    int slot_idx = endpoint_to_slot(sync_active_ep);
    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        arm_probe_locked(slot_idx, CHORDIS_PROBE_LOCAL_SRC, new_source_id,
                         chordis_slot_get_suppress_layer(slot_idx),
                         CHORDIS_SYNC_FLAG_SYNC_REQ, evt);
        send_evt = true;
    }
    SYNC_UNLOCK();

    if (send_evt) {
        dispatch_evt_unlocked(target, evt);
    }
}

static void on_local_layer_change(bool new_suppress_layer, int64_t timestamp) {
    (void)timestamp;
    bool emit = false, ime_on = false, suppressed = false;
    uint8_t source_id = 0;
    bool send_evt = false;
    struct chordis_sync_endpoint target = sync_active_ep;
    uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE];

    SYNC_LOCK();
    target = sync_active_ep;
    int slot_idx = endpoint_to_slot(sync_active_ep);
    if (slot_idx >= 0) {
        chordis_slot_set_suppress_layer(slot_idx, new_suppress_layer);
    }
    sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        arm_probe_locked(slot_idx, CHORDIS_PROBE_LOCAL_LAYER, source_id,
                         new_suppress_layer,
                         CHORDIS_SYNC_FLAG_SYNC_REQ | CHORDIS_SYNC_FLAG_LAYER_MODE_CHANGED,
                         evt);
        send_evt = true;
    }
    SYNC_UNLOCK();

    if (send_evt) {
        dispatch_evt_unlocked(target, evt);
    }
    emit_ime_state_changed_unlocked(emit, source_id, ime_on, suppressed);
}

void chordis_host_sync_init(void) {
    SYNC_LOCK();
    cancel_probe_locked();
#if defined(CONFIG_ZMK_BLE) && !defined(CONFIG_ZMK_USB)
    sync_active_ep = chordis_sync_ep_ble(-1);
#else
    sync_active_ep = chordis_sync_ep_usb();
#endif
    memset(sync_slots, 0, sizeof(sync_slots));
    for (int i = 0; i < CHORDIS_SYNC_SLOT_COUNT; i++) {
        chordis_slot_reset_suppress_layer(i);
    }
    chordis_sources_set_active_endpoint_slot(endpoint_to_slot(sync_active_ep));

    uint8_t initial_source = 0;
    bool initial_ime_on = false;
    bool initial_suppressed = false;
    active_effective_state_locked(&initial_source, &initial_ime_on, &initial_suppressed);
    last_emitted_valid = true;
    last_emitted_source_id = initial_source;
    last_emitted_ime_on = initial_ime_on;
    last_emitted_layer_suppressed = initial_suppressed;
    chordis_set_current_source_id(initial_source);
    chordis_engine_set_sync_state(initial_ime_on, initial_suppressed);
    SYNC_UNLOCK();

    chordis_register_local_source_change_cb(on_local_source_change);
    chordis_register_local_src_pressed_cb(on_local_src_pressed);
    chordis_register_local_layer_change_cb(on_local_layer_change);
}

void chordis_host_sync_set_initial_endpoint(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    sync_active_ep = ep;
    chordis_sources_set_active_endpoint_slot(endpoint_to_slot(ep));
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    last_emitted_valid = true;
    last_emitted_source_id = source_id;
    last_emitted_ime_on = ime_on;
    last_emitted_layer_suppressed = suppressed;
    chordis_set_current_source_id(source_id);
    chordis_engine_set_sync_state(ime_on, suppressed);
    SYNC_UNLOCK();
}

void chordis_host_sync_set_active_endpoint(struct chordis_sync_endpoint ep,
                                           int64_t timestamp) {
    bool emit = false, ime_on = false, suppressed = false;
    uint8_t source_id = 0;
    bool send_evt = false;
    uint8_t evt[CHORDIS_HOST_SYNC_REPORT_SIZE];

    SYNC_LOCK();
    cancel_probe_locked();
    sync_active_ep = ep;

    int slot_idx = endpoint_to_slot(ep);
    chordis_sources_set_active_endpoint_slot(slot_idx);

    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();

    if (slot_idx >= 0 && sync_slots[slot_idx].helper_known) {
        bool slot_sup = chordis_slot_get_suppress_layer(slot_idx);
        apply_source_layer_locked(sync_slots[slot_idx].source_id, slot_sup, timestamp);
        sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
        arm_probe_locked(slot_idx, CHORDIS_PROBE_ENDPOINT,
                         sync_slots[slot_idx].source_id, slot_sup,
                         CHORDIS_SYNC_FLAG_SYNC_REQ, evt);
        send_evt = true;
    } else {
        chordis_set_current_source_id(0);
        apply_source_layer_locked(0, false, timestamp);
        sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
    }
    SYNC_UNLOCK();

    if (send_evt) {
        dispatch_evt_unlocked(ep, evt);
    }
    emit_ime_state_changed_unlocked(emit, source_id, ime_on, suppressed);
}

void chordis_host_sync_on_disconnect(struct chordis_sync_endpoint ep) {
    bool emit = false, ime_on = false, suppressed = false;
    uint8_t source_id = 0;

    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    if (slot_idx >= 0) {
        if (probe_slot == slot_idx) {
            cancel_probe_locked();
        }
        sync_slots[slot_idx].helper_known = false;
        sync_slots[slot_idx].source_id = 0;
        chordis_slot_reset_suppress_layer(slot_idx);
        if (slot_idx == endpoint_to_slot(sync_active_ep) &&
            chordis_active_is_layer_suppressed() &&
            chordis_engine_get_active_layer() > 0) {
            apply_source_layer_locked(0, true, k_uptime_get());
        }
    }
    sync_engine_and_prepare_event_locked(&emit, &source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, source_id, ime_on, suppressed);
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
    uint8_t source_id = req[4];
    uint8_t req_flags = req[5];
    bool emit = false, emit_ime_on = false, emit_suppressed = false;
    uint8_t emit_source_id = 0;

    SYNC_LOCK();

    switch (cmd) {
    case CHORDIS_SYNC_CMD_QUERY:
        /* Pure read-only probe: never alters helper_known, source_id, or layers. */
        format_ack_locked(sender, rsp);
        break;

    case CHORDIS_SYNC_CMD_SOURCE: {
        int slot_idx = endpoint_to_slot(sender);
        if (slot_idx >= 0) {
            bool suppress_layer =
                (req_flags & CHORDIS_SYNC_REQ_FLAG_SUPPRESS_LAYER) != 0;
            if (probe_slot == slot_idx) {
                cancel_probe_locked();
            }
            sync_slots[slot_idx].helper_known = true;
            sync_slots[slot_idx].source_id = source_id;
            chordis_slot_set_suppress_layer(slot_idx, suppress_layer);

            if (endpoints_equal(sender, sync_active_ep)) {
                apply_source_layer_locked(source_id, suppress_layer, timestamp);
                sync_engine_and_prepare_event_locked(&emit, &emit_source_id,
                                                     &emit_ime_on,
                                                     &emit_suppressed);
            }
        }
        format_ack_locked(sender, rsp);
        break;
    }

    case CHORDIS_SYNC_CMD_BYE: {
        int slot_idx = endpoint_to_slot(sender);
        if (slot_idx >= 0) {
            if (probe_slot == slot_idx) {
                cancel_probe_locked();
            }
            sync_slots[slot_idx].helper_known = false;
            sync_slots[slot_idx].source_id = 0;
            chordis_slot_reset_suppress_layer(slot_idx);
            if (endpoints_equal(sender, sync_active_ep) &&
                chordis_active_is_layer_suppressed() &&
                chordis_engine_get_active_layer() > 0) {
                apply_source_layer_locked(0, true, timestamp);
            }
        }
        sync_engine_and_prepare_event_locked(&emit, &emit_source_id,
                                             &emit_ime_on, &emit_suppressed);
        format_ack_locked(sender, rsp);
        break;
    }

    default:
        SYNC_UNLOCK();
        chordis_host_sync_format_err(CHORDIS_SYNC_ERR_BAD_CMD, sender, rsp);
        return;
    }

    SYNC_UNLOCK();

    emit_ime_state_changed_unlocked(emit, emit_source_id, emit_ime_on,
                                    emit_suppressed);
}

bool chordis_host_sync_is_helper_known(struct chordis_sync_endpoint ep) {
    SYNC_LOCK();
    int slot_idx = endpoint_to_slot(ep);
    bool known = (slot_idx >= 0) && sync_slots[slot_idx].helper_known;
    SYNC_UNLOCK();
    return known;
}

uint8_t chordis_host_sync_get_source_id(void) {
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    SYNC_LOCK();
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();
    (void)ime_on;
    (void)suppressed;
    return source_id;
}

bool chordis_host_sync_is_ime_on(void) {
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    SYNC_LOCK();
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();
    (void)source_id;
    (void)suppressed;
    return ime_on;
}

bool chordis_host_sync_is_layer_suppressed(void) {
    uint8_t source_id = 0;
    bool ime_on = false;
    bool suppressed = false;
    SYNC_LOCK();
    active_effective_state_locked(&source_id, &ime_on, &suppressed);
    SYNC_UNLOCK();
    (void)source_id;
    (void)ime_on;
    return suppressed;
}
