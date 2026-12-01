/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Chordis character-character combo table generated directly in Flash (RODATA)
 * from `zmk,chord-input-char-combo` DT nodes. Passing the const tables to the
 * engine avoids duplicating several KB of immutable combo data in RAM.
 */

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/keys.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define DT_DRV_COMPAT zmk_chord_input_char_combo

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define _COMBO_HAS_RESULT(n)   DT_INST_NODE_HAS_PROP(n, result)
#define _COMBO_HAS_BINDINGS(n) DT_INST_NODE_HAS_PROP(n, bindings)

#define _COUNT_BINDING_COMBO(n) + _COMBO_HAS_BINDINGS(n)

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <=
                 CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS,
             "CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS is smaller than the "
             "number of enabled zmk,chord-input-char-combo nodes");

BUILD_ASSERT((0 DT_INST_FOREACH_STATUS_OKAY(_COUNT_BINDING_COMBO)) <=
                 CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS,
             "CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS is smaller than the "
             "number of enabled binding-result zmk,chord-input-char-combo nodes");

#define _VALIDATE_COMBO(n)                                                                         \
    BUILD_ASSERT(_COMBO_HAS_RESULT(n) != _COMBO_HAS_BINDINGS(n),                                   \
                 "zmk,chord-input-char-combo must specify exactly one of result or bindings");     \
    BUILD_ASSERT(COND_CODE_1(_COMBO_HAS_BINDINGS(n),                                               \
                             (DT_INST_PROP_LEN(n, bindings) == 1), (1)),                           \
                 "zmk,chord-input-char-combo bindings must contain exactly 1 entry");

DT_INST_FOREACH_STATUS_OKAY(_VALIDATE_COMBO)

#define _COMBO_MATCH_MODE(n)                                                                       \
    COND_CODE_1(                                                                                   \
        DT_INST_NODE_HAS_PROP(n, match_mode),                                                      \
        ((enum chordis_combo_match_mode)(DT_ENUM_IDX(DT_DRV_INST(n), match_mode) + 1)),            \
        (CHORDIS_COMBO_MATCH_INHERIT))

/* Assign sequential compile-time indices 0..N-1 to binding-result combos. */
#define _CB_ENUM_ELEM(n) COND_CODE_1(_COMBO_HAS_BINDINGS(n), (_cdis_cb_idx_##n,), ())
enum {
    DT_INST_FOREACH_STATUS_OKAY(_CB_ENUM_ELEM)
    _cdis_cb_idx_count
};

/* Leading sentinel keeps the array valid ISO C11 when 0 binding combos exist. */
#define _CB_BINDING_ELEM(n)                                                                        \
    COND_CODE_1(_COMBO_HAS_BINDINGS(n), (ZMK_KEYMAP_EXTRACT_BINDING(0, DT_DRV_INST(n)),), ())

static const struct zmk_behavior_binding dt_combo_bindings[] = {
    { .behavior_dev = NULL, .param1 = 0, .param2 = 0 },
    DT_INST_FOREACH_STATUS_OKAY(_CB_BINDING_ELEM)
};

BUILD_ASSERT(ARRAY_SIZE(dt_combo_bindings) - 1u == (size_t)_cdis_cb_idx_count,
             "combo binding enum count mismatch");

#define _COMBO_RESULT_EXPR(n)                                                                      \
    COND_CODE_1(_COMBO_HAS_BINDINGS(n),                                                            \
                ((uint32_t)(CHORDIS_COMBO_BINDING_BASE + _cdis_cb_idx_##n)),                       \
                ((uint32_t)DT_INST_PROP(n, result)))

#define _COMBO_ENTRY(n)                                                                            \
    {                                                                                              \
        .kana_a = (uint32_t)DT_INST_PROP(n, kana_a),                                               \
        .kana_b = (uint32_t)DT_INST_PROP(n, kana_b),                                               \
        .kana_c = (uint32_t)DT_INST_PROP_OR(n, kana_c, KANA_NONE),                                 \
        .result = _COMBO_RESULT_EXPR(n),                                                           \
        .match_mode = (uint8_t)_COMBO_MATCH_MODE(n),                                               \
    },

static const struct chordis_char_combo_entry dt_char_combos[] = {
    DT_INST_FOREACH_STATUS_OKAY(_COMBO_ENTRY)
};

static int nicola_char_combo_init(void) {
    chordis_set_static_char_combos(dt_char_combos, ARRAY_SIZE(dt_char_combos),
                                   _cdis_cb_idx_count > 0 ? &dt_combo_bindings[1] : NULL,
                                   (size_t)_cdis_cb_idx_count);
    return 0;
}

SYS_INIT(nicola_char_combo_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
