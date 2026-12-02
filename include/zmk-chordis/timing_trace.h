/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Non-blocking timing telemetry over Vendor Raw HID (RSP_TRACE, 20-byte v4
 * backwards-compatible extension).
 *
 * Zero runtime overhead when disabled: callers check chordis_trace_active_for()
 * via a single atomic read before constructing any record. Never acquires
 * host_sync_mutex so it is safe to invoke from inside chordis_engine_mutex.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/host_sync.h>
#include <zmk-chordis/keys.h>

#if defined(CONFIG_ZMK_CHORDIS_TIMING_TRACE) || defined(CHORDIS_HOST_TEST)
#define CHORDIS_TIMING_TRACE_COMPILED 1
#else
#define CHORDIS_TIMING_TRACE_COMPILED 0
#endif

/* ── Special encodings ────────────────────────────────────── */

#define CHORDIS_TRACE_MS_NA       0xFFFFu
#define CHORDIS_TRACE_MS_MAX      0xFFFEu
#define CHORDIS_TRACE_POS_NA      0xFFu

#define CHORDIS_TRACE_KANA_SHIFT_BASE 0xF0u /* 0xF0..0xF3 = shift 0..3 */
#define CHORDIS_TRACE_KANA_BINDING    0xFDu /* behavior binding combo/hold */
#define CHORDIS_TRACE_KANA_RAW        0xFEu /* CDIS_KEY(...) raw ZMK keycode */
#define CHORDIS_TRACE_KANA_NONE       0xFFu /* empty / N/A / anonymized */

/* ── Event kinds (byte 5) ─────────────────────────────────── */

/* Category 0: Character combos (CHORDIS_SYNC_TRACE_CAT_COMBO) */
#define CHORDIS_TRACE_KIND_COMBO_COMMIT     0x01u
#define CHORDIS_TRACE_KIND_COMBO_ROLLOVER   0x02u
#define CHORDIS_TRACE_KIND_COMBO_GAP_REJECT 0x03u
#define CHORDIS_TRACE_KIND_COMBO_3KEY_CMP   0x04u
#define CHORDIS_TRACE_KIND_COMBO_TIMEOUT    0x05u

/* Category 1: Thumb shifts (CHORDIS_SYNC_TRACE_CAT_THUMB) */
#define CHORDIS_TRACE_KIND_THUMB_POSTFIX    0x10u
#define CHORDIS_TRACE_KIND_THUMB_SEQ_CHECK  0x11u
#define CHORDIS_TRACE_KIND_THUMB_3KEY_CMP   0x12u

/* Category 2: Built-in hold-tap (CHORDIS_SYNC_TRACE_CAT_HT) */
#define CHORDIS_TRACE_KIND_HT_RESOLVE       0x20u

/* ── Outcome codes (byte 6, lower 4 bits) ─────────────────── */

/* COMBO_COMMIT outcomes */
#define CHORDIS_TRACE_COMBO_ON_PRESS        0u
#define CHORDIS_TRACE_COMBO_NESTED_RELEASE  1u
#define CHORDIS_TRACE_COMBO_CROSS_OK        2u
#define CHORDIS_TRACE_COMBO_3RD_KEY         3u
#define CHORDIS_TRACE_COMBO_CHAIN_3KEY      4u
#define CHORDIS_TRACE_COMBO_DIRECT_3KEY     5u
#define CHORDIS_TRACE_COMBO_THUMB           6u
#define CHORDIS_TRACE_COMBO_TIMEOUT_COMMIT  7u

/* COMBO_ROLLOVER outcomes */
#define CHORDIS_TRACE_ROLLOVER_MIN_OVERLAP  0u
#define CHORDIS_TRACE_ROLLOVER_RATIO        1u
#define CHORDIS_TRACE_ROLLOVER_CHAIN_ONLY   2u

/* COMBO_GAP_REJECT outcomes */
#define CHORDIS_TRACE_GAP_EXCEEDED_MAX_GAP  0u
#define CHORDIS_TRACE_GAP_EXCEEDED_TIMEOUT  1u

/* COMBO_3KEY_CMP outcomes */
#define CHORDIS_TRACE_3KEY_KEEP_12          0u
#define CHORDIS_TRACE_3KEY_PREFER_23        1u

/* COMBO_TIMEOUT outcomes */
#define CHORDIS_TRACE_TIMEOUT_STILL_HELD    0u
#define CHORDIS_TRACE_TIMEOUT_RELEASED      1u

/* THUMB_POSTFIX outcomes */
#define CHORDIS_TRACE_POSTFIX_TIMEOUT       0u
#define CHORDIS_TRACE_POSTFIX_THUMB_UP      1u
#define CHORDIS_TRACE_POSTFIX_CHAR_D1       2u
#define CHORDIS_TRACE_POSTFIX_OTHER_THUMB   3u
#define CHORDIS_TRACE_POSTFIX_MISS_TIMEOUT  4u

/* THUMB_SEQ_CHECK outcomes */
#define CHORDIS_TRACE_SEQ_SIMULTANEOUS      0u
#define CHORDIS_TRACE_SEQ_MIN_OVERLAP       1u
#define CHORDIS_TRACE_SEQ_RATIO             2u
#define CHORDIS_TRACE_SEQ_SLOW_PREFIX       3u

/* THUMB_3KEY_CMP outcomes */
#define CHORDIS_TRACE_THUMB_CMP_FIRST       0u /* d1 <= d2 or t1 <= t2 */
#define CHORDIS_TRACE_THUMB_CMP_SECOND      1u /* d1 > d2 or t1 > t2 */

/* HT_RESOLVE outcomes (0..7 = TAP, 8..15 = HOLD) */
#define CHORDIS_TRACE_HT_TAP_OWN_RELEASE    0u
#define CHORDIS_TRACE_HT_TAP_QUICK_TAP      1u
#define CHORDIS_TRACE_HT_TAP_PRIOR_IDLE     2u
#define CHORDIS_TRACE_HT_TAP_POSITIONAL     3u
#define CHORDIS_TRACE_HT_TAP_GRACE_RESCUED  4u
#define CHORDIS_TRACE_HT_TAP_3KEY_COMBO     5u
#define CHORDIS_TRACE_HT_TAP_FORCE          6u
#define CHORDIS_TRACE_HT_HOLD_TIMER         8u
#define CHORDIS_TRACE_HT_HOLD_INTERRUPT     9u
#define CHORDIS_TRACE_HT_HOLD_GRACE_EXPIRED 10u
#define CHORDIS_TRACE_HT_HOLD_GRACE_3RD_KEY 11u

/* ── Upper-4-bit flags (byte 6) ───────────────────────────── */

#define CHORDIS_TRACE_OUTCOME_MASK          0x0Fu
#define CHORDIS_TRACE_FLAG_BIT0             (1u << 4) /* COMBO: shifted / THUMB: oneshot or prefix / HT: tap-preferred */
#define CHORDIS_TRACE_FLAG_BIT1             (1u << 5) /* COMBO: 3key / THUMB: oneshot / HT: partner_combo_ambiguous */
#define CHORDIS_TRACE_FLAG_BIT2             (1u << 6) /* HT: passthrough_tap */
#define CHORDIS_TRACE_FLAG_ANON             (1u << 7) /* pos/kana anonymized by firmware */

/* ── Record structure (compact, stack-friendly) ───────────── */

struct chordis_trace_record {
    uint8_t  category; /* CHORDIS_SYNC_TRACE_CAT_* */
    uint8_t  kind;     /* CHORDIS_TRACE_KIND_* */
    uint8_t  outcome;  /* lower 4 bits outcome + upper 4 bits flags (ANON set automatically) */
    uint8_t  layer;    /* active layer index */
    uint16_t val1_ms;
    uint16_t val2_ms;
    uint16_t limit_ms;
    uint8_t  pos1;
    uint8_t  pos2;
    uint8_t  kana1;
    uint8_t  kana2;
    uint8_t  result_kana;
    uint8_t  aux;
};

static inline uint16_t chordis_trace_clamp_ms(int64_t ms) {
    if (ms <= 0) {
        return 0u;
    }
    if (ms >= (int64_t)CHORDIS_TRACE_MS_MAX) {
        return CHORDIS_TRACE_MS_MAX;
    }
    return (uint16_t)ms;
}

static inline uint8_t chordis_trace_encode_kana(uint32_t kana) {
    if (kana == KANA_NONE) {
        return CHORDIS_TRACE_KANA_NONE;
    }
    if (kana >= CDIS_RAW_KEYCODE_THRESHOLD) {
        return CHORDIS_TRACE_KANA_RAW;
    }
    if (kana >= CHORDIS_COMBO_BINDING_BASE) {
        return CHORDIS_TRACE_KANA_BINDING;
    }
    if (kana < CHORDIS_TRACE_KANA_SHIFT_BASE) {
        return (uint8_t)kana;
    }
    return CHORDIS_TRACE_KANA_RAW;
}

static inline uint8_t chordis_trace_encode_shift(enum chordis_thumb_side side) {
    return (uint8_t)(CHORDIS_TRACE_KANA_SHIFT_BASE + ((uint8_t)side & 0x03u));
}

static inline uint8_t chordis_trace_encode_pos(uint32_t pos) {
    return (pos < 255u) ? (uint8_t)pos : CHORDIS_TRACE_POS_NA;
}

typedef void (*chordis_trace_tx_cb_t)(
    struct chordis_sync_endpoint target,
    const uint8_t pkt[CHORDIS_HOST_SYNC_REPORT_SIZE]);

#if CHORDIS_TIMING_TRACE_COMPILED

bool chordis_trace_active_for(uint8_t category_bit);
void chordis_trace_emit(const struct chordis_trace_record *rec);

/* Control API invoked by chordis_host_sync.c and transport */
void chordis_trace_register_tx_cb(chordis_trace_tx_cb_t cb);
void chordis_trace_reset(void);
void chordis_trace_set_active_slot(int slot_idx);
void chordis_trace_configure(int slot_idx, bool enable, bool anonymize,
                             uint8_t cat_mask, uint8_t lease_sec);
void chordis_trace_on_slot_stopped(int slot_idx);
bool chordis_trace_is_active_for_slot(int slot_idx);
void chordis_trace_on_tx_result(bool ok);

#else /* !CHORDIS_TIMING_TRACE_COMPILED */

static inline bool chordis_trace_active_for(uint8_t category_bit) {
    (void)category_bit;
    return false;
}

static inline void chordis_trace_emit(const struct chordis_trace_record *rec) {
    (void)rec;
}

static inline void chordis_trace_register_tx_cb(chordis_trace_tx_cb_t cb) {
    (void)cb;
}

static inline void chordis_trace_reset(void) {}

static inline void chordis_trace_set_active_slot(int slot_idx) {
    (void)slot_idx;
}

static inline void chordis_trace_configure(int slot_idx, bool enable, bool anonymize,
                                           uint8_t cat_mask, uint8_t lease_sec) {
    (void)slot_idx;
    (void)enable;
    (void)anonymize;
    (void)cat_mask;
    (void)lease_sec;
}

static inline void chordis_trace_on_slot_stopped(int slot_idx) {
    (void)slot_idx;
}

static inline bool chordis_trace_is_active_for_slot(int slot_idx) {
    (void)slot_idx;
    return false;
}

static inline void chordis_trace_on_tx_result(bool ok) {
    (void)ok;
}

#endif /* CHORDIS_TIMING_TRACE_COMPILED */
