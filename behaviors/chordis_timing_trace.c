/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Lock-free timing trace telemetry core (RSP_TRACE, 20-byte v4 extension).
 *
 * State is packed into a single atomic word so chordis_trace_active_for() and
 * chordis_trace_emit() can run from inside chordis_engine_mutex without ever
 * touching host_sync_mutex.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <zmk-chordis/timing_trace.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

/* Packed atomic config layout:
 *   bits 0..2  : category mask (CHORDIS_SYNC_TRACE_CAT_*)
 *   bit  3     : anonymize
 *   bits 4..8  : target slot index (0..16, 31 = none)
 *   bit  9     : active_matches_target (1 iff enabled && active_slot == target_slot)
 *   bit  10    : enabled
 */
#define TRACE_CFG_CAT_MASK       0x07
#define TRACE_CFG_ANON_BIT       (1 << 3)
#define TRACE_CFG_SLOT_SHIFT     4
#define TRACE_CFG_SLOT_MASK      (0x1F << TRACE_CFG_SLOT_SHIFT)
#define TRACE_CFG_SLOT_NONE      0x1F
#define TRACE_CFG_ACTIVE_MATCH   (1 << 9)
#define TRACE_CFG_ENABLED_BIT    (1 << 10)

#define TRACE_MAX_CONSECUTIVE_TX_FAILURES 8

static atomic_t trace_cfg = 0;
static atomic_t trace_seq = 0;
static atomic_t trace_active_slot = -1;
static atomic_t trace_tx_fail_streak = 0;

static chordis_trace_tx_cb_t trace_tx_cb;

static struct k_work_delayable trace_lease_work;
static bool trace_lease_work_inited;

static struct chordis_sync_endpoint slot_to_ep(int slot_idx) {
    if (slot_idx == CDIS_EP_SLOT_USB) {
        return chordis_sync_ep_usb();
    }
    if (slot_idx > CDIS_EP_SLOT_USB && slot_idx < CDIS_EP_SLOT_COUNT) {
        return chordis_sync_ep_ble(slot_idx - 1);
    }
    return chordis_sync_ep_ble(-1);
}

static void disable_trace_internal(void) {
    atomic_set(&trace_cfg, 0);
    atomic_set(&trace_tx_fail_streak, 0);
    if (trace_lease_work_inited) {
        k_work_cancel_delayable(&trace_lease_work);
    }
}

static void trace_lease_expired_handler(struct k_work *work) {
    (void)work;
    if ((atomic_get(&trace_cfg) & TRACE_CFG_ENABLED_BIT) != 0) {
        LOG_INF("chordis timing-trace: lease expired; disabling");
        atomic_set(&trace_cfg, 0);
        atomic_set(&trace_tx_fail_streak, 0);
    }
}

void chordis_trace_register_tx_cb(chordis_trace_tx_cb_t cb) {
    trace_tx_cb = cb;
}

void chordis_trace_reset(void) {
    disable_trace_internal();
    atomic_set(&trace_seq, 0);
    atomic_set(&trace_active_slot, -1);
}

void chordis_trace_set_active_slot(int slot_idx) {
    atomic_set(&trace_active_slot, slot_idx);

    atomic_val_t cur = atomic_get(&trace_cfg);
    if ((cur & TRACE_CFG_ENABLED_BIT) == 0) {
        return;
    }
    int target_slot = (int)((cur & TRACE_CFG_SLOT_MASK) >> TRACE_CFG_SLOT_SHIFT);
    if (target_slot != slot_idx) {
        /* Endpoint switched away from the tracing host: stop immediately to
         * avoid sending idle traffic or stale telemetry. */
        disable_trace_internal();
    }
}

void chordis_trace_configure(int slot_idx, bool enable, bool anonymize,
                             uint8_t cat_mask, uint8_t lease_sec) {
    if (!enable) {
        chordis_trace_on_slot_stopped(slot_idx);
        return;
    }
    if (slot_idx < 0 || slot_idx >= CDIS_EP_SLOT_COUNT) {
        disable_trace_internal();
        return;
    }

    uint8_t eff_cat = (cat_mask == 0u)
                          ? CHORDIS_SYNC_TRACE_CAT_ALL
                          : (cat_mask & CHORDIS_SYNC_TRACE_CAT_ALL);
    if (eff_cat == 0u) {
        disable_trace_internal();
        return;
    }

    uint32_t eff_lease = (lease_sec == 0u)
                             ? CHORDIS_SYNC_TRACE_DEFAULT_LEASE_SEC
                             : (uint32_t)lease_sec;

    atomic_val_t cur = atomic_get(&trace_cfg);
    bool was_same_slot =
        ((cur & TRACE_CFG_ENABLED_BIT) != 0) &&
        ((int)((cur & TRACE_CFG_SLOT_MASK) >> TRACE_CFG_SLOT_SHIFT) == slot_idx);
    if (!was_same_slot) {
        atomic_set(&trace_seq, 0);
    }
    atomic_set(&trace_tx_fail_streak, 0);

    atomic_val_t next = TRACE_CFG_ENABLED_BIT |
                        (atomic_val_t)(eff_cat & TRACE_CFG_CAT_MASK) |
                        ((atomic_val_t)(slot_idx & 0x1F) << TRACE_CFG_SLOT_SHIFT);
    if (anonymize) {
        next |= TRACE_CFG_ANON_BIT;
    }
    if (atomic_get(&trace_active_slot) == slot_idx) {
        next |= TRACE_CFG_ACTIVE_MATCH;
    }

    if (!trace_lease_work_inited) {
        k_work_init_delayable(&trace_lease_work, trace_lease_expired_handler);
        trace_lease_work_inited = true;
    }
    atomic_set(&trace_cfg, next);
    k_work_reschedule(&trace_lease_work, K_MSEC((int32_t)(eff_lease * 1000u)));
}

void chordis_trace_on_slot_stopped(int slot_idx) {
    atomic_val_t cur = atomic_get(&trace_cfg);
    if ((cur & TRACE_CFG_ENABLED_BIT) == 0) {
        return;
    }
    int target_slot = (int)((cur & TRACE_CFG_SLOT_MASK) >> TRACE_CFG_SLOT_SHIFT);
    if (target_slot == slot_idx) {
        disable_trace_internal();
    }
}

bool chordis_trace_is_active_for_slot(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= CDIS_EP_SLOT_COUNT) {
        return false;
    }
    atomic_val_t cur = atomic_get(&trace_cfg);
    if ((cur & TRACE_CFG_ENABLED_BIT) == 0) {
        return false;
    }
    int target_slot = (int)((cur & TRACE_CFG_SLOT_MASK) >> TRACE_CFG_SLOT_SHIFT);
    return target_slot == slot_idx;
}

void chordis_trace_on_tx_result(bool ok) {
    if (ok) {
        atomic_set(&trace_tx_fail_streak, 0);
        return;
    }
    atomic_val_t prev = atomic_inc(&trace_tx_fail_streak);
    if (prev + 1 >= TRACE_MAX_CONSECUTIVE_TX_FAILURES) {
        LOG_WRN("chordis timing-trace: %d consecutive TX failures; auto-disabling",
                TRACE_MAX_CONSECUTIVE_TX_FAILURES);
        atomic_set(&trace_cfg, 0);
        atomic_set(&trace_tx_fail_streak, 0);
    }
}

bool chordis_trace_active_for(uint8_t category_bit) {
    atomic_val_t cfg = atomic_get(&trace_cfg);
    return ((cfg & TRACE_CFG_ACTIVE_MATCH) != 0) &&
           ((cfg & (atomic_val_t)category_bit) != 0);
}

void chordis_trace_emit(const struct chordis_trace_record *rec) {
    if (rec == NULL) {
        return;
    }
    atomic_val_t cfg = atomic_get(&trace_cfg);
    if ((cfg & TRACE_CFG_ACTIVE_MATCH) == 0 ||
        (cfg & (atomic_val_t)rec->category) == 0) {
        return;
    }

    chordis_trace_tx_cb_t cb = trace_tx_cb;
    if (cb == NULL) {
        return;
    }

    int target_slot = (int)((cfg & TRACE_CFG_SLOT_MASK) >> TRACE_CFG_SLOT_SHIFT);
    bool anon = (cfg & TRACE_CFG_ANON_BIT) != 0;
    uint8_t seq = (uint8_t)(atomic_inc(&trace_seq) & 0xFF);
    uint8_t outcome = rec->outcome;
    if (anon) {
        outcome |= CHORDIS_TRACE_FLAG_ANON;
    }

    uint8_t pkt[CHORDIS_HOST_SYNC_REPORT_SIZE];
    pkt[0] = CHORDIS_HOST_SYNC_MAGIC_0;
    pkt[1] = CHORDIS_HOST_SYNC_MAGIC_1;
    pkt[2] = CHORDIS_HOST_SYNC_VERSION;
    pkt[3] = CHORDIS_SYNC_RSP_TRACE;
    pkt[4] = seq;
    pkt[5] = rec->kind;
    pkt[6] = outcome;
    pkt[7] = rec->layer;
    pkt[8] = (uint8_t)(rec->val1_ms & 0xFFu);
    pkt[9] = (uint8_t)((rec->val1_ms >> 8) & 0xFFu);
    pkt[10] = (uint8_t)(rec->val2_ms & 0xFFu);
    pkt[11] = (uint8_t)((rec->val2_ms >> 8) & 0xFFu);
    pkt[12] = (uint8_t)(rec->limit_ms & 0xFFu);
    pkt[13] = (uint8_t)((rec->limit_ms >> 8) & 0xFFu);
    pkt[14] = anon ? CHORDIS_TRACE_POS_NA : rec->pos1;
    pkt[15] = anon ? CHORDIS_TRACE_POS_NA : rec->pos2;
    pkt[16] = anon ? CHORDIS_TRACE_KANA_NONE : rec->kana1;
    pkt[17] = anon ? CHORDIS_TRACE_KANA_NONE : rec->kana2;
    pkt[18] = anon ? CHORDIS_TRACE_KANA_NONE : rec->result_kana;
    pkt[19] = (anon && rec->kind == CHORDIS_TRACE_KIND_COMBO_COMMIT &&
               ((rec->outcome & CHORDIS_TRACE_OUTCOME_MASK) == CHORDIS_TRACE_COMBO_CHAIN_3KEY ||
                (rec->outcome & CHORDIS_TRACE_OUTCOME_MASK) == CHORDIS_TRACE_COMBO_DIRECT_3KEY))
                  ? CHORDIS_TRACE_KANA_NONE
                  : rec->aux;

    cb(slot_to_ep(target_slot), pkt);
}
