/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA character-character combo registration.
 * Each DT node with compatible "zmk,chord-input-char-combo" registers
 * a combo entry in the engine's combo table at init time.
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

#define _REGISTER_COMBO_RESULT(n)                                                                  \
    chordis_register_char_combo3_with_mode(                                                        \
        DT_INST_PROP(n, kana_a),                                                                   \
        DT_INST_PROP(n, kana_b),                                                                   \
        DT_INST_PROP_OR(n, kana_c, KANA_NONE),                                                     \
        DT_INST_PROP(n, result),                                                                   \
        _COMBO_MATCH_MODE(n));

#define _REGISTER_COMBO_BINDING(n)                                                                 \
    do {                                                                                           \
        const struct zmk_behavior_binding binding_##n =                                            \
            ZMK_KEYMAP_EXTRACT_BINDING(0, DT_DRV_INST(n));                                         \
        chordis_register_char_combo3_binding_with_mode(                                            \
            DT_INST_PROP(n, kana_a),                                                               \
            DT_INST_PROP(n, kana_b),                                                               \
            DT_INST_PROP_OR(n, kana_c, KANA_NONE),                                                 \
            &binding_##n,                                                                          \
            _COMBO_MATCH_MODE(n));                                                                 \
    } while (0);

#define REGISTER_COMBO(n)                                                                          \
    COND_CODE_1(_COMBO_HAS_BINDINGS(n),                                                            \
                (_REGISTER_COMBO_BINDING(n)),                                                      \
                (_REGISTER_COMBO_RESULT(n)))

static int nicola_char_combo_init(void) {
    DT_INST_FOREACH_STATUS_OKAY(REGISTER_COMBO)
    return 0;
}

SYS_INIT(nicola_char_combo_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
