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

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/keys.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define DT_DRV_COMPAT zmk_chord_input_char_combo

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <=
                 CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS,
             "CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS is smaller than the "
             "number of enabled zmk,chord-input-char-combo nodes");

#define REGISTER_COMBO(n)                                                                          \
    chordis_register_char_combo3_with_mode(                                                        \
        DT_INST_PROP(n, kana_a),                                                                   \
        DT_INST_PROP(n, kana_b),                                                                   \
        DT_INST_PROP_OR(n, kana_c, KANA_NONE),                                                     \
        DT_INST_PROP(n, result),                                                                   \
        COND_CODE_1(                                                                               \
            DT_INST_NODE_HAS_PROP(n, match_mode),                                                  \
            ((enum chordis_combo_match_mode)(DT_ENUM_IDX(DT_DRV_INST(n), match_mode) + 1)),       \
            (CHORDIS_COMBO_MATCH_INHERIT)));

static int nicola_char_combo_init(void) {
    DT_INST_FOREACH_STATUS_OKAY(REGISTER_COMBO)
    return 0;
}

SYS_INIT(nicola_char_combo_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
