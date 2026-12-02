/*
 * Devicetree fixture macros for compiling the real Chordis behavior adapters
 * and listeners under CHORDIS_ADAPTER_HOST_TEST.
 */
#pragma once

#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <zmk-chordis/keys.h>
#include <zephyr/sys/util.h>

struct device;
extern const struct device mock_ext_pt_provider;
extern const struct device __test_dev_zmk_behavior_chord_input_passthrough_word_0;
extern const struct device __test_dev_zmk_behavior_chord_input_passthrough_word_1;

#define _CDIS_CAT2(a, b) a##b
#define CDIS_CAT2(a, b) _CDIS_CAT2(a, b)
#define _CDIS_CAT3(a, b, c) a##b##c
#define CDIS_CAT3(a, b, c) _CDIS_CAT3(a, b, c)
#define _CDIS_CAT4(a, b, c, d) a##b##c##d
#define CDIS_CAT4(a, b, c, d) _CDIS_CAT4(a, b, c, d)
#define _CDIS_CAT6(a, b, c, d, e, f) a##b##c##d##e##f
#define CDIS_CAT6(a, b, c, d, e, f) _CDIS_CAT6(a, b, c, d, e, f)

#define DT_HAS_COMPAT_STATUS_OKAY(compat) 1
#define DT_NUM_INST_STATUS_OKAY(compat)   CDIS_CAT2(TEST_DT_NUM_, compat)
#define DT_INST(inst, compat)             CDIS_CAT4(TEST_DT_NODE_, compat, _, inst)
#define DT_COMPAT_GET_ANY_STATUS_OKAY(compat) DT_INST(0, compat)
#define DT_DRV_INST(n)                    DT_INST(n, DT_DRV_COMPAT)
#define DT_INST_FOREACH_STATUS_OKAY(fn)   CDIS_CAT2(TEST_DT_FOREACH_, DT_DRV_COMPAT)(fn)
#define DT_PARENT(node)                   CDIS_CAT2(TEST_DT_PARENT_, node)
#define DT_NODE_HAS_COMPAT(node, compat)  CDIS_CAT4(TEST_DT_COMPAT_, node, _, compat)
#define DT_NODE_HAS_STATUS(node, status)  1
#define DT_INST_FOREACH_CHILD_STATUS_OKAY(n, fn) \
    CDIS_CAT2(TEST_DT_CHILDREN_, DT_DRV_INST(n))(fn)

#define DT_NODE_HAS_PROP(node, prop)      CDIS_CAT4(TEST_DT_HAS_, node, _, prop)
#define DT_INST_NODE_HAS_PROP(n, prop)    DT_NODE_HAS_PROP(DT_DRV_INST(n), prop)
#define DT_PROP(node, prop)               CDIS_CAT4(TEST_DT_PROP_, node, _, prop)
#define DT_INST_PROP(n, prop)             DT_PROP(DT_DRV_INST(n), prop)
#define DT_PROP_LEN(node, prop)           CDIS_CAT4(TEST_DT_LEN_, node, _, prop)
#define DT_INST_PROP_LEN(n, prop)         DT_PROP_LEN(DT_DRV_INST(n), prop)
#define DT_PROP_BY_IDX(node, prop, idx)   CDIS_CAT6(TEST_DT_IDX_, node, _, prop, _, idx)
#define DT_INST_PROP_BY_IDX(n, prop, idx) DT_PROP_BY_IDX(DT_DRV_INST(n), prop, idx)
#define DT_PROP_HAS_IDX(node, prop, idx) \
    CDIS_CAT6(TEST_DT_HASIDX_, node, _, prop, _, idx)
#define DT_INST_PROP_HAS_IDX(n, prop, idx) \
    DT_PROP_HAS_IDX(DT_DRV_INST(n), prop, idx)
#define DT_PROP_OR(node, prop, def) \
    COND_CODE_1(DT_NODE_HAS_PROP(node, prop), (DT_PROP(node, prop)), (def))
#define DT_INST_PROP_OR(n, prop, def)     DT_PROP_OR(DT_DRV_INST(n), prop, def)
#define DT_ENUM_IDX(node, prop)           DT_PROP(node, prop)
#define DT_PHANDLE_BY_IDX(node, prop, idx) DT_PROP_BY_IDX(node, prop, idx)
#define DT_INST_PHANDLE(n, prop)          DT_PROP(DT_DRV_INST(n), prop)
#define DT_INST_PHANDLE_BY_IDX(n, prop, idx) DT_PROP_BY_IDX(DT_DRV_INST(n), prop, idx)
#define DT_FOREACH_PROP_ELEM(node, prop, fn) \
    CDIS_CAT4(TEST_DT_FOREACH_ELEM_, node, _, prop)(node, prop, fn)

#define DEVICE_DT_NAME(node)              CDIS_CAT2(TEST_DT_DEVNAME_, node)
#define DEVICE_DT_GET(node)               CDIS_CAT2(TEST_DT_DEVGET_, node)
#define DEVICE_DT_INST_GET(n)             (&CDIS_CAT4(__test_dev_, DT_DRV_COMPAT, _, n))
#define ZMK_KEYMAP_EXTRACT_BINDING(idx, node) CDIS_CAT4(TEST_DT_BINDING_, node, _, idx)

/* ── Shared phandle target devices ──────────────────────────── */
#define TEST_DT_DEVNAME_dev_kp            "kp"
#define TEST_DT_DEVNAME_dev_mo            "mo"
#define TEST_DT_DEVGET_ext_pt_0           (&mock_ext_pt_provider)

/* ── zmk,chord-input-config (1 instance) ────────────────────── */
#define TEST_DT_NUM_zmk_chord_input_config 1
#define TEST_DT_NODE_zmk_chord_input_config_0 cfg_0
#define TEST_DT_HAS_cfg_0_timeout_ms                     1
#define TEST_DT_PROP_cfg_0_timeout_ms                    100
#define TEST_DT_HAS_cfg_0_combo_timeout_ms               1
#define TEST_DT_PROP_cfg_0_combo_timeout_ms              300
#define TEST_DT_HAS_cfg_0_combo_max_gap_ms               0
#define TEST_DT_HAS_cfg_0_combo_sequential_ratio_threshold 0
#define TEST_DT_HAS_cfg_0_combo_sequential_min_overlap_ms 0
#define TEST_DT_HAS_cfg_0_default_combo_match_mode       0
#define TEST_DT_HAS_cfg_0_combo_commit_mode              0
#define TEST_DT_HAS_cfg_0_default_hold_tap_flavor        0
#define TEST_DT_HAS_cfg_0_default_hold_trigger_on_release 0
#define TEST_DT_HAS_cfg_0_sequential_ratio_threshold     1
#define TEST_DT_PROP_cfg_0_sequential_ratio_threshold    2
#define TEST_DT_HAS_cfg_0_sequential_min_overlap_ms      1
#define TEST_DT_PROP_cfg_0_sequential_min_overlap_ms     20
#define TEST_DT_HAS_cfg_0_thumb_shift_mode               0
#define TEST_DT_HAS_cfg_0_thumb_watchdog_ms              1
#define TEST_DT_PROP_cfg_0_thumb_watchdog_ms             5000
#define TEST_DT_HAS_cfg_0_default_tapping_term_ms        1
#define TEST_DT_PROP_cfg_0_default_tapping_term_ms       200
#define TEST_DT_HAS_cfg_0_default_quick_tap_ms           1
#define TEST_DT_PROP_cfg_0_default_quick_tap_ms          0
#define TEST_DT_HAS_cfg_0_default_require_prior_idle_ms  1
#define TEST_DT_PROP_cfg_0_default_require_prior_idle_ms 0
#define TEST_DT_HAS_cfg_0_hold_after_partner_release_ms  1
#define TEST_DT_PROP_cfg_0_hold_after_partner_release_ms 30
#define TEST_DT_HAS_cfg_0_auto_off_ime_keycode           1
#define TEST_DT_PROP_cfg_0_auto_off_ime_keycode          LANG2
#define TEST_DT_HAS_cfg_0_auto_off_keys                  1
#define TEST_DT_FOREACH_ELEM_cfg_0_auto_off_keys(node, prop, fn) \
    fn(node, prop, 0) fn(node, prop, 1)
#define TEST_DT_IDX_cfg_0_auto_off_keys_0                (MOD_LGUI | MOD_RGUI)
#define TEST_DT_IDX_cfg_0_auto_off_keys_1                SPACE
#define TEST_DT_HAS_cfg_0_passthrough_behaviors          1
#define TEST_DT_FOREACH_ELEM_cfg_0_passthrough_behaviors(node, prop, fn) \
    fn(node, prop, 0)
#define TEST_DT_IDX_cfg_0_passthrough_behaviors_0        ext_pt_0

/* ── zmk,behavior-chord-input (13 instances for adapter + E2E HT tests) */
#define TEST_DT_FOREACH_zmk_behavior_chord_input(fn) \
    fn(0) fn(1) fn(2) fn(3) fn(4) fn(5) fn(6) fn(7) fn(8) fn(9) fn(10) fn(11) fn(12)
#define TEST_DT_NODE_zmk_behavior_chord_input_0  cdis_0
#define TEST_DT_NODE_zmk_behavior_chord_input_1  cdis_1
#define TEST_DT_NODE_zmk_behavior_chord_input_2  cdis_2
#define TEST_DT_NODE_zmk_behavior_chord_input_3  cdis_3
#define TEST_DT_NODE_zmk_behavior_chord_input_4  cdis_4
#define TEST_DT_NODE_zmk_behavior_chord_input_5  cdis_5
#define TEST_DT_NODE_zmk_behavior_chord_input_6  cdis_6
#define TEST_DT_NODE_zmk_behavior_chord_input_7  cdis_7
#define TEST_DT_NODE_zmk_behavior_chord_input_8  cdis_8
#define TEST_DT_NODE_zmk_behavior_chord_input_9  cdis_9
#define TEST_DT_NODE_zmk_behavior_chord_input_10 cdis_10
#define TEST_DT_NODE_zmk_behavior_chord_input_11 cdis_11
#define TEST_DT_NODE_zmk_behavior_chord_input_12 cdis_12

/* 0: cdis_plain (KA / GA / KI) */
#define TEST_DT_DEVNAME_cdis_0 "cdis_plain"
#define TEST_DT_LEN_cdis_0_keys 3
#define TEST_DT_HASIDX_cdis_0_keys_0 1
#define TEST_DT_HASIDX_cdis_0_keys_1 1
#define TEST_DT_HASIDX_cdis_0_keys_2 1
#define TEST_DT_HASIDX_cdis_0_keys_3 0
#define TEST_DT_HASIDX_cdis_0_keys_4 0
#define TEST_DT_IDX_cdis_0_keys_0 KANA_KA
#define TEST_DT_IDX_cdis_0_keys_1 KANA_GA
#define TEST_DT_IDX_cdis_0_keys_2 KANA_KI
#define TEST_DT_HAS_cdis_0_hold_behavior 0
#define TEST_DT_HAS_cdis_0_hold_param    0
#define TEST_DT_HAS_cdis_0_flavor        0
#define TEST_DT_HAS_cdis_0_tapping_term_ms 0
#define TEST_DT_HAS_cdis_0_quick_tap_ms 0
#define TEST_DT_HAS_cdis_0_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_0_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_0_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_0_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_0_hold_trigger_key_positions {}

/* 1: cdis_ht (SA / ZA / SI, LSHFT, tt=180, trigger={20,21}) */
#define TEST_DT_DEVNAME_cdis_1 "cdis_ht"
#define TEST_DT_LEN_cdis_1_keys 3
#define TEST_DT_HASIDX_cdis_1_keys_0 1
#define TEST_DT_HASIDX_cdis_1_keys_1 1
#define TEST_DT_HASIDX_cdis_1_keys_2 1
#define TEST_DT_HASIDX_cdis_1_keys_3 0
#define TEST_DT_HASIDX_cdis_1_keys_4 0
#define TEST_DT_IDX_cdis_1_keys_0 KANA_SA
#define TEST_DT_IDX_cdis_1_keys_1 KANA_ZA
#define TEST_DT_IDX_cdis_1_keys_2 KANA_SI
#define TEST_DT_HAS_cdis_1_hold_behavior 1
#define TEST_DT_PROP_cdis_1_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_1_hold_param    1
#define TEST_DT_PROP_cdis_1_hold_param   LSHFT
#define TEST_DT_HAS_cdis_1_flavor        0
#define TEST_DT_HAS_cdis_1_tapping_term_ms 1
#define TEST_DT_PROP_cdis_1_tapping_term_ms 180
#define TEST_DT_HAS_cdis_1_quick_tap_ms 0
#define TEST_DT_HAS_cdis_1_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_1_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_1_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_1_hold_trigger_key_positions 2
#define TEST_DT_PROP_cdis_1_hold_trigger_key_positions { 20, 21 }

/* 2: cdis_ht_tap_pref (TA / DA / TI, LCTRL, tt=200, flavor=tap-preferred) */
#define TEST_DT_DEVNAME_cdis_2 "cdis_ht_tap_pref"
#define TEST_DT_LEN_cdis_2_keys 3
#define TEST_DT_HASIDX_cdis_2_keys_0 1
#define TEST_DT_HASIDX_cdis_2_keys_1 1
#define TEST_DT_HASIDX_cdis_2_keys_2 1
#define TEST_DT_HASIDX_cdis_2_keys_3 0
#define TEST_DT_HASIDX_cdis_2_keys_4 0
#define TEST_DT_IDX_cdis_2_keys_0 KANA_TA
#define TEST_DT_IDX_cdis_2_keys_1 KANA_DA
#define TEST_DT_IDX_cdis_2_keys_2 KANA_TI
#define TEST_DT_HAS_cdis_2_hold_behavior 1
#define TEST_DT_PROP_cdis_2_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_2_hold_param    1
#define TEST_DT_PROP_cdis_2_hold_param   LCTRL
#define TEST_DT_HAS_cdis_2_flavor        1
#define TEST_DT_PROP_cdis_2_flavor       2
#define TEST_DT_HAS_cdis_2_tapping_term_ms 1
#define TEST_DT_PROP_cdis_2_tapping_term_ms 200
#define TEST_DT_HAS_cdis_2_quick_tap_ms 0
#define TEST_DT_HAS_cdis_2_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_2_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_2_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_2_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_2_hold_trigger_key_positions {}

/* 3: cdis_ht_a_lgui (RO, LGUI, balanced, trigger_on_release, right hand={20..24,30}) */
#define TEST_DT_DEVNAME_cdis_3 "cdis_ht_a_lgui"
#define TEST_DT_LEN_cdis_3_keys 3
#define TEST_DT_HASIDX_cdis_3_keys_0 1
#define TEST_DT_HASIDX_cdis_3_keys_1 1
#define TEST_DT_HASIDX_cdis_3_keys_2 1
#define TEST_DT_HASIDX_cdis_3_keys_3 0
#define TEST_DT_HASIDX_cdis_3_keys_4 0
#define TEST_DT_IDX_cdis_3_keys_0 KANA_RO
#define TEST_DT_IDX_cdis_3_keys_1 KANA_GA
#define TEST_DT_IDX_cdis_3_keys_2 KANA_ZA
#define TEST_DT_HAS_cdis_3_hold_behavior 1
#define TEST_DT_PROP_cdis_3_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_3_hold_param    1
#define TEST_DT_PROP_cdis_3_hold_param   LGUI
#define TEST_DT_HAS_cdis_3_flavor        1
#define TEST_DT_PROP_cdis_3_flavor       1
#define TEST_DT_HAS_cdis_3_tapping_term_ms 1
#define TEST_DT_PROP_cdis_3_tapping_term_ms 200
#define TEST_DT_HAS_cdis_3_quick_tap_ms 0
#define TEST_DT_HAS_cdis_3_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_3_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_3_hold_trigger_on_release 1
#define TEST_DT_PROP_cdis_3_hold_trigger_on_release 1
#define TEST_DT_LEN_cdis_3_hold_trigger_key_positions 6
#define TEST_DT_PROP_cdis_3_hold_trigger_key_positions { 20, 21, 22, 23, 24, 30 }

/* 4: cdis_ht_d_lshft (TO, LSHFT, balanced, trigger_on_release, right hand={20..24,30}) */
#define TEST_DT_DEVNAME_cdis_4 "cdis_ht_d_lshft"
#define TEST_DT_LEN_cdis_4_keys 3
#define TEST_DT_HASIDX_cdis_4_keys_0 1
#define TEST_DT_HASIDX_cdis_4_keys_1 1
#define TEST_DT_HASIDX_cdis_4_keys_2 1
#define TEST_DT_HASIDX_cdis_4_keys_3 0
#define TEST_DT_HASIDX_cdis_4_keys_4 0
#define TEST_DT_IDX_cdis_4_keys_0 KANA_TO
#define TEST_DT_IDX_cdis_4_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_4_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_4_hold_behavior 1
#define TEST_DT_PROP_cdis_4_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_4_hold_param    1
#define TEST_DT_PROP_cdis_4_hold_param   LSHFT
#define TEST_DT_HAS_cdis_4_flavor        1
#define TEST_DT_PROP_cdis_4_flavor       1
#define TEST_DT_HAS_cdis_4_tapping_term_ms 1
#define TEST_DT_PROP_cdis_4_tapping_term_ms 200
#define TEST_DT_HAS_cdis_4_quick_tap_ms 0
#define TEST_DT_HAS_cdis_4_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_4_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_4_hold_trigger_on_release 1
#define TEST_DT_PROP_cdis_4_hold_trigger_on_release 1
#define TEST_DT_LEN_cdis_4_hold_trigger_key_positions 6
#define TEST_DT_PROP_cdis_4_hold_trigger_key_positions { 20, 21, 22, 23, 24, 30 }

/* 5: cdis_ht_f_lctrl (KA / GA / ZA / DAKUTEN_L, LCTRL, balanced, tt=280, grace=45, right={20..24,30}) */
#define TEST_DT_DEVNAME_cdis_5 "cdis_ht_f_lctrl"
#define TEST_DT_LEN_cdis_5_keys 4
#define TEST_DT_HASIDX_cdis_5_keys_0 1
#define TEST_DT_HASIDX_cdis_5_keys_1 1
#define TEST_DT_HASIDX_cdis_5_keys_2 1
#define TEST_DT_HASIDX_cdis_5_keys_3 1
#define TEST_DT_HASIDX_cdis_5_keys_4 0
#define TEST_DT_IDX_cdis_5_keys_0 KANA_KA
#define TEST_DT_IDX_cdis_5_keys_1 KANA_GA
#define TEST_DT_IDX_cdis_5_keys_2 KANA_ZA
#define TEST_DT_IDX_cdis_5_keys_3 KANA_DAKUTEN_L
#define TEST_DT_HAS_cdis_5_hold_behavior 1
#define TEST_DT_PROP_cdis_5_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_5_hold_param    1
#define TEST_DT_PROP_cdis_5_hold_param   LCTRL
#define TEST_DT_HAS_cdis_5_flavor        1
#define TEST_DT_PROP_cdis_5_flavor       1
#define TEST_DT_HAS_cdis_5_tapping_term_ms 1
#define TEST_DT_PROP_cdis_5_tapping_term_ms 280
#define TEST_DT_HAS_cdis_5_quick_tap_ms 0
#define TEST_DT_HAS_cdis_5_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_5_hold_after_partner_release_ms 1
#define TEST_DT_PROP_cdis_5_hold_after_partner_release_ms 45
#define TEST_DT_HAS_cdis_5_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_5_hold_trigger_key_positions 6
#define TEST_DT_PROP_cdis_5_hold_trigger_key_positions { 20, 21, 22, 23, 24, 30 }

/* 6: cdis_ht_j_rctrl (TO / DAKUTEN_R, RCTRL, balanced, left={1..5,10..13}) */
#define TEST_DT_DEVNAME_cdis_6 "cdis_ht_j_rctrl"
#define TEST_DT_LEN_cdis_6_keys 3
#define TEST_DT_HASIDX_cdis_6_keys_0 1
#define TEST_DT_HASIDX_cdis_6_keys_1 1
#define TEST_DT_HASIDX_cdis_6_keys_2 1
#define TEST_DT_HASIDX_cdis_6_keys_3 0
#define TEST_DT_HASIDX_cdis_6_keys_4 0
#define TEST_DT_IDX_cdis_6_keys_0 KANA_TO
#define TEST_DT_IDX_cdis_6_keys_1 KANA_DAKUTEN_R
#define TEST_DT_IDX_cdis_6_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_6_hold_behavior 1
#define TEST_DT_PROP_cdis_6_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_6_hold_param    1
#define TEST_DT_PROP_cdis_6_hold_param   RCTRL
#define TEST_DT_HAS_cdis_6_flavor        1
#define TEST_DT_PROP_cdis_6_flavor       1
#define TEST_DT_HAS_cdis_6_tapping_term_ms 1
#define TEST_DT_PROP_cdis_6_tapping_term_ms 200
#define TEST_DT_HAS_cdis_6_quick_tap_ms 0
#define TEST_DT_HAS_cdis_6_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_6_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_6_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_6_hold_trigger_key_positions 9
#define TEST_DT_PROP_cdis_6_hold_trigger_key_positions { 1, 2, 3, 4, 5, 10, 11, 12, 13 }

/* 7: cdis_ht_mo (SI, &mo 4, balanced, tt=200) */
#define TEST_DT_DEVNAME_cdis_7 "cdis_ht_mo"
#define TEST_DT_LEN_cdis_7_keys 3
#define TEST_DT_HASIDX_cdis_7_keys_0 1
#define TEST_DT_HASIDX_cdis_7_keys_1 1
#define TEST_DT_HASIDX_cdis_7_keys_2 1
#define TEST_DT_HASIDX_cdis_7_keys_3 0
#define TEST_DT_HASIDX_cdis_7_keys_4 0
#define TEST_DT_IDX_cdis_7_keys_0 KANA_SI
#define TEST_DT_IDX_cdis_7_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_7_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_7_hold_behavior 1
#define TEST_DT_PROP_cdis_7_hold_behavior dev_mo
#define TEST_DT_HAS_cdis_7_hold_param    1
#define TEST_DT_PROP_cdis_7_hold_param   4
#define TEST_DT_HAS_cdis_7_flavor        1
#define TEST_DT_PROP_cdis_7_flavor       1
#define TEST_DT_HAS_cdis_7_tapping_term_ms 1
#define TEST_DT_PROP_cdis_7_tapping_term_ms 200
#define TEST_DT_HAS_cdis_7_quick_tap_ms 0
#define TEST_DT_HAS_cdis_7_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_7_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_7_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_7_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_7_hold_trigger_key_positions {}

/* 8: cdis_ku (KU plain, combo with DAKUTEN_L -> GU) */
#define TEST_DT_DEVNAME_cdis_8 "cdis_ku"
#define TEST_DT_LEN_cdis_8_keys 3
#define TEST_DT_HASIDX_cdis_8_keys_0 1
#define TEST_DT_HASIDX_cdis_8_keys_1 1
#define TEST_DT_HASIDX_cdis_8_keys_2 1
#define TEST_DT_HASIDX_cdis_8_keys_3 0
#define TEST_DT_HASIDX_cdis_8_keys_4 0
#define TEST_DT_IDX_cdis_8_keys_0 KANA_KU
#define TEST_DT_IDX_cdis_8_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_8_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_8_hold_behavior 0
#define TEST_DT_HAS_cdis_8_hold_param    0
#define TEST_DT_HAS_cdis_8_flavor        0
#define TEST_DT_HAS_cdis_8_tapping_term_ms 0
#define TEST_DT_HAS_cdis_8_quick_tap_ms 0
#define TEST_DT_HAS_cdis_8_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_8_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_8_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_8_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_8_hold_trigger_key_positions {}

/* 9: cdis_si_plain (SI plain, for 3-key chain SI + YO + DAKUTEN_L -> ZYO) */
#define TEST_DT_DEVNAME_cdis_9 "cdis_si_plain"
#define TEST_DT_LEN_cdis_9_keys 3
#define TEST_DT_HASIDX_cdis_9_keys_0 1
#define TEST_DT_HASIDX_cdis_9_keys_1 1
#define TEST_DT_HASIDX_cdis_9_keys_2 1
#define TEST_DT_HASIDX_cdis_9_keys_3 0
#define TEST_DT_HASIDX_cdis_9_keys_4 0
#define TEST_DT_IDX_cdis_9_keys_0 KANA_SI
#define TEST_DT_IDX_cdis_9_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_9_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_9_hold_behavior 0
#define TEST_DT_HAS_cdis_9_hold_param    0
#define TEST_DT_HAS_cdis_9_flavor        0
#define TEST_DT_HAS_cdis_9_tapping_term_ms 0
#define TEST_DT_HAS_cdis_9_quick_tap_ms 0
#define TEST_DT_HAS_cdis_9_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_9_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_9_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_9_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_9_hold_trigger_key_positions {}

/* 10: cdis_yo_plain (YO plain) */
#define TEST_DT_DEVNAME_cdis_10 "cdis_yo_plain"
#define TEST_DT_LEN_cdis_10_keys 3
#define TEST_DT_HASIDX_cdis_10_keys_0 1
#define TEST_DT_HASIDX_cdis_10_keys_1 1
#define TEST_DT_HASIDX_cdis_10_keys_2 1
#define TEST_DT_HASIDX_cdis_10_keys_3 0
#define TEST_DT_HASIDX_cdis_10_keys_4 0
#define TEST_DT_IDX_cdis_10_keys_0 KANA_YO
#define TEST_DT_IDX_cdis_10_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_10_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_10_hold_behavior 0
#define TEST_DT_HAS_cdis_10_hold_param    0
#define TEST_DT_HAS_cdis_10_flavor        0
#define TEST_DT_HAS_cdis_10_tapping_term_ms 0
#define TEST_DT_HAS_cdis_10_quick_tap_ms 0
#define TEST_DT_HAS_cdis_10_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_10_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_10_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_10_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_10_hold_trigger_key_positions {}

/* 11: cdis_ht_no_tor (RO, LGUI, balanced, hold_trigger_on_release=false, right={20..24,30}) */
#define TEST_DT_DEVNAME_cdis_11 "cdis_ht_no_tor"
#define TEST_DT_LEN_cdis_11_keys 3
#define TEST_DT_HASIDX_cdis_11_keys_0 1
#define TEST_DT_HASIDX_cdis_11_keys_1 1
#define TEST_DT_HASIDX_cdis_11_keys_2 1
#define TEST_DT_HASIDX_cdis_11_keys_3 0
#define TEST_DT_HASIDX_cdis_11_keys_4 0
#define TEST_DT_IDX_cdis_11_keys_0 KANA_RO
#define TEST_DT_IDX_cdis_11_keys_1 KANA_NONE
#define TEST_DT_IDX_cdis_11_keys_2 KANA_NONE
#define TEST_DT_HAS_cdis_11_hold_behavior 1
#define TEST_DT_PROP_cdis_11_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_11_hold_param    1
#define TEST_DT_PROP_cdis_11_hold_param   LGUI
#define TEST_DT_HAS_cdis_11_flavor        1
#define TEST_DT_PROP_cdis_11_flavor       1
#define TEST_DT_HAS_cdis_11_tapping_term_ms 1
#define TEST_DT_PROP_cdis_11_tapping_term_ms 200
#define TEST_DT_HAS_cdis_11_quick_tap_ms 0
#define TEST_DT_HAS_cdis_11_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_11_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_11_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_11_hold_trigger_key_positions 6
#define TEST_DT_PROP_cdis_11_hold_trigger_key_positions { 20, 21, 22, 23, 24, 30 }

/* 12: cdis_ht_qt_pi (HA, LGUI, balanced, qt=150, prior_idle=120) */
#define TEST_DT_DEVNAME_cdis_12 "cdis_ht_qt_pi"
#define TEST_DT_LEN_cdis_12_keys 3
#define TEST_DT_HASIDX_cdis_12_keys_0 1
#define TEST_DT_HASIDX_cdis_12_keys_1 1
#define TEST_DT_HASIDX_cdis_12_keys_2 1
#define TEST_DT_HASIDX_cdis_12_keys_3 0
#define TEST_DT_HASIDX_cdis_12_keys_4 0
#define TEST_DT_IDX_cdis_12_keys_0 KANA_HA
#define TEST_DT_IDX_cdis_12_keys_1 KANA_BA
#define TEST_DT_IDX_cdis_12_keys_2 KANA_PA
#define TEST_DT_HAS_cdis_12_hold_behavior 1
#define TEST_DT_PROP_cdis_12_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_12_hold_param    1
#define TEST_DT_PROP_cdis_12_hold_param   LGUI
#define TEST_DT_HAS_cdis_12_flavor        1
#define TEST_DT_PROP_cdis_12_flavor       1
#define TEST_DT_HAS_cdis_12_tapping_term_ms 1
#define TEST_DT_PROP_cdis_12_tapping_term_ms 200
#define TEST_DT_HAS_cdis_12_quick_tap_ms 1
#define TEST_DT_PROP_cdis_12_quick_tap_ms 150
#define TEST_DT_HAS_cdis_12_require_prior_idle_ms 1
#define TEST_DT_PROP_cdis_12_require_prior_idle_ms 120
#define TEST_DT_HAS_cdis_12_hold_after_partner_release_ms 0
#define TEST_DT_HAS_cdis_12_hold_trigger_on_release 0
#define TEST_DT_LEN_cdis_12_hold_trigger_key_positions 0
#define TEST_DT_PROP_cdis_12_hold_trigger_key_positions {}

/* ── zmk,behavior-chord-input-thumb (2 instances) ───────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_thumb(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_behavior_chord_input_thumb_0 thumb_0
#define TEST_DT_NODE_zmk_behavior_chord_input_thumb_1 thumb_1
#define TEST_DT_DEVNAME_thumb_0 "cdis_thumb_l"
#define TEST_DT_PROP_thumb_0_side 0
#define TEST_DT_IDX_thumb_0_bindings_0 dev_kp
#define TEST_DT_DEVNAME_thumb_1 "cdis_thumb_r"
#define TEST_DT_PROP_thumb_1_side 1
#define TEST_DT_IDX_thumb_1_bindings_0 dev_kp

/* ── zmk,chord-input-source (4 top-level instances -> default profile) ─ */
#define TEST_DT_NUM_zmk_chord_input_source 4
#define TEST_DT_FOREACH_zmk_chord_input_source(fn) fn(0) fn(1) fn(2) fn(3)
#define TEST_DT_NODE_zmk_chord_input_source_0 src_0
#define TEST_DT_NODE_zmk_chord_input_source_1 src_1
#define TEST_DT_NODE_zmk_chord_input_source_2 src_2
#define TEST_DT_NODE_zmk_chord_input_source_3 src_3

#define TEST_DT_PARENT_src_0 root_node
#define TEST_DT_PARENT_src_1 root_node
#define TEST_DT_PARENT_src_2 root_node
#define TEST_DT_PARENT_src_3 root_node
#define TEST_DT_COMPAT_root_node_zmk_chord_input_profile 0

#define TEST_DT_PROP_src_0_source_id 0
#define TEST_DT_HAS_src_0_layer      1
#define TEST_DT_PROP_src_0_layer     0
#define TEST_DT_HAS_src_0_keycode    1
#define TEST_DT_PROP_src_0_keycode   LANG2

#define TEST_DT_PROP_src_1_source_id 1
#define TEST_DT_HAS_src_1_layer      1
#define TEST_DT_PROP_src_1_layer     2
#define TEST_DT_HAS_src_1_keycode    1
#define TEST_DT_PROP_src_1_keycode   LANG1

#define TEST_DT_PROP_src_2_source_id 2
#define TEST_DT_HAS_src_2_layer      1
#define TEST_DT_PROP_src_2_layer     2
#define TEST_DT_HAS_src_2_keycode    1
#define TEST_DT_PROP_src_2_keycode   LC(LS(K))

#define TEST_DT_PROP_src_3_source_id 3
#define TEST_DT_HAS_src_3_layer      1
#define TEST_DT_PROP_src_3_layer     3
#define TEST_DT_HAS_src_3_keycode    1
#define TEST_DT_PROP_src_3_keycode   0

/* ── zmk,chord-input-profile (2 endpoint-specific profiles: BLE#1 & BLE#2) */
#define TEST_DT_NUM_zmk_chord_input_profile 2
#define TEST_DT_FOREACH_zmk_chord_input_profile(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_chord_input_profile_0 prof_win
#define TEST_DT_NODE_zmk_chord_input_profile_1 prof_ipad

/* prof_win: BLE#1 (17 = CDIS_EP_BLE(1)), keycodes INT5 / INT4, layer 3 */
#define TEST_DT_HAS_prof_win_profile_id 0
#define TEST_DT_HAS_prof_win_label 1
#define TEST_DT_PROP_prof_win_label "Win NICOLA"
#define TEST_DT_HAS_prof_win_endpoints 1
#define TEST_DT_LEN_prof_win_endpoints 1
#define TEST_DT_FOREACH_ELEM_prof_win_endpoints(node, prop, fn) fn(node, prop, 0)
#define TEST_DT_IDX_prof_win_endpoints_0 17
#define TEST_DT_HAS_prof_win_suppress_layer_default 0
#define TEST_DT_CHILDREN_prof_win(fn) fn(prof_win_en) fn(prof_win_ja)
#define TEST_DT_COMPAT_prof_win_en_zmk_chord_input_source 1
#define TEST_DT_COMPAT_prof_win_ja_zmk_chord_input_source 1
#define TEST_DT_PARENT_prof_win_en prof_win
#define TEST_DT_PARENT_prof_win_ja prof_win
#define TEST_DT_PROP_prof_win_en_source_id 0
#define TEST_DT_HAS_prof_win_en_layer      1
#define TEST_DT_PROP_prof_win_en_layer     0
#define TEST_DT_PROP_prof_win_en_keycode   LC(E)
#define TEST_DT_PROP_prof_win_ja_source_id 1
#define TEST_DT_HAS_prof_win_ja_layer      1
#define TEST_DT_PROP_prof_win_ja_layer     3
#define TEST_DT_PROP_prof_win_ja_keycode   LC(J)

/* prof_ipad: BLE#2 (18 = CDIS_EP_BLE(2)), suppress-layer-default = true, explicit profile-id = 5 */
#define TEST_DT_HAS_prof_ipad_profile_id 1
#define TEST_DT_PROP_prof_ipad_profile_id 5
#define TEST_DT_HAS_prof_ipad_label 1
#define TEST_DT_PROP_prof_ipad_label "iPad Default Mode"
#define TEST_DT_HAS_prof_ipad_endpoints 1
#define TEST_DT_LEN_prof_ipad_endpoints 1
#define TEST_DT_FOREACH_ELEM_prof_ipad_endpoints(node, prop, fn) fn(node, prop, 0)
#define TEST_DT_IDX_prof_ipad_endpoints_0 18
#define TEST_DT_HAS_prof_ipad_suppress_layer_default 1
#define TEST_DT_PROP_prof_ipad_suppress_layer_default 1
#define TEST_DT_CHILDREN_prof_ipad(fn) fn(prof_ipad_en) fn(prof_ipad_ja)
#define TEST_DT_COMPAT_prof_ipad_en_zmk_chord_input_source 1
#define TEST_DT_COMPAT_prof_ipad_ja_zmk_chord_input_source 1
#define TEST_DT_PARENT_prof_ipad_en prof_ipad
#define TEST_DT_PARENT_prof_ipad_ja prof_ipad
#define TEST_DT_PROP_prof_ipad_en_source_id 0
#define TEST_DT_HAS_prof_ipad_en_layer      1
#define TEST_DT_PROP_prof_ipad_en_layer     0
#define TEST_DT_PROP_prof_ipad_en_keycode   LANG2
#define TEST_DT_PROP_prof_ipad_ja_source_id 1
#define TEST_DT_HAS_prof_ipad_ja_layer      1
#define TEST_DT_PROP_prof_ipad_ja_layer     2
#define TEST_DT_PROP_prof_ipad_ja_keycode   LANG1

/* ── zmk,behavior-chord-input-source (1 instance) ───────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_source(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_source_0 csrc_0
#define TEST_DT_DEVNAME_csrc_0 "cdis_src"

/* ── zmk,behavior-chord-input-layer (1 instance) ────────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_layer(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_layer_0 clayer_0
#define TEST_DT_DEVNAME_clayer_0 "cdis_layer"

/* ── zmk,behavior-chord-input-profile (1 instance) ──────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_profile(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_profile_0 cprof_0
#define TEST_DT_DEVNAME_cprof_0 "cdis_prof"

/* ── zmk,behavior-chord-input-passthrough (2 instances) ─────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_passthrough(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_behavior_chord_input_passthrough_0 pt_0
#define TEST_DT_NODE_zmk_behavior_chord_input_passthrough_1 pt_1
#define TEST_DT_DEVNAME_pt_0 "cdis_pt_ctrl"
#define TEST_DT_BINDING_pt_0_0 { .behavior_dev = "kp", .param1 = LCTRL, .param2 = 0 }
#define TEST_DT_PROP_pt_0_boundary_only 0
#define TEST_DT_DEVNAME_pt_1 "cdis_bd_caps"
#define TEST_DT_BINDING_pt_1_0 { .behavior_dev = "caps_word", .param1 = 0, .param2 = 0 }
#define TEST_DT_PROP_pt_1_boundary_only 1

/* ── zmk,behavior-chord-input-passthrough-hold (1 instance) ── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_passthrough_hold(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_passthrough_hold_0 pt_hold_0
#define TEST_DT_DEVNAME_pt_hold_0 "cdis_pt_hold"

/* ── zmk,behavior-chord-input-passthrough-word (2 instances) ── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_passthrough_word(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_behavior_chord_input_passthrough_word_0 ptw_0
#define TEST_DT_NODE_zmk_behavior_chord_input_passthrough_word_1 ptw_1
#define TEST_DT_DEVNAME_ptw_0 "cdis_pt_word"
#define TEST_DT_HAS_ptw_0_ime_keycode 0
#define TEST_DT_HAS_ptw_0_ime_restore_keycode 0
#define TEST_DT_HAS_ptw_0_continue_list 1
#define TEST_DT_LEN_ptw_0_continue_list 3
#define TEST_DT_IDX_ptw_0_continue_list_0 MINUS
#define TEST_DT_IDX_ptw_0_continue_list_1 UNDERSCORE
#define TEST_DT_IDX_ptw_0_continue_list_2 BSPC
#define TEST_DT_PROP_ptw_0_strict_modifiers 0
#define TEST_DT_DEVNAME_ptw_1 "cdis_pt_word_strict"
#define TEST_DT_HAS_ptw_1_ime_keycode 1
#define TEST_DT_PROP_ptw_1_ime_keycode LANG2
#define TEST_DT_HAS_ptw_1_ime_restore_keycode 1
#define TEST_DT_PROP_ptw_1_ime_restore_keycode LANG1
#define TEST_DT_HAS_ptw_1_continue_list 1
#define TEST_DT_LEN_ptw_1_continue_list 3
#define TEST_DT_IDX_ptw_1_continue_list_0 MINUS
#define TEST_DT_IDX_ptw_1_continue_list_1 UNDERSCORE
#define TEST_DT_IDX_ptw_1_continue_list_2 BSPC
#define TEST_DT_PROP_ptw_1_strict_modifiers 1

/* ── zmk,behavior-chord-input-kana (1 instance) ─────────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_kana(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_kana_0 kana_0
#define TEST_DT_DEVNAME_kana_0 "cdis_kana"

/* ── zmk,chord-input-combo-set (3 sets: cset_0 base, cset_1 isolated, cset_2 override) */
#define TEST_DT_NUM_zmk_chord_input_combo_set 3
#define TEST_DT_FOREACH_zmk_chord_input_combo_set(fn) fn(0) fn(1) fn(2)
#define TEST_DT_NODE_zmk_chord_input_combo_set_0 cset_0
#define TEST_DT_NODE_zmk_chord_input_combo_set_1 cset_1
#define TEST_DT_NODE_zmk_chord_input_combo_set_2 cset_2

#define TEST_DT_COMPAT_cset_0_zmk_chord_input_combo_set 1
#define TEST_DT_COMPAT_cset_1_zmk_chord_input_combo_set 1
#define TEST_DT_COMPAT_cset_2_zmk_chord_input_combo_set 1

#define TEST_DT_CHILDREN_cset_0(fn) fn(combo_0) fn(combo_1) fn(combo_2)
#define TEST_DT_CHILDREN_cset_1(fn) fn(combo_3)
#define TEST_DT_CHILDREN_cset_2(fn) fn(combo_4) fn(combo_5)

#define TEST_DT_PARENT_combo_0 cset_0
#define TEST_DT_LEN_combo_0_keys          2
#define TEST_DT_HASIDX_combo_0_keys_0     1
#define TEST_DT_HASIDX_combo_0_keys_1     1
#define TEST_DT_HASIDX_combo_0_keys_2     0
#define TEST_DT_IDX_combo_0_keys_0        KANA_NO
#define TEST_DT_IDX_combo_0_keys_1        KANA_MO
#define TEST_DT_HAS_combo_0_result        1
#define TEST_DT_PROP_combo_0_result       KANA_ME
#define TEST_DT_HAS_combo_0_bindings      0
#define TEST_DT_HAS_combo_0_match_mode    0

#define TEST_DT_PARENT_combo_1 cset_0
#define TEST_DT_LEN_combo_1_keys          3
#define TEST_DT_HASIDX_combo_1_keys_0     1
#define TEST_DT_HASIDX_combo_1_keys_1     1
#define TEST_DT_HASIDX_combo_1_keys_2     1
#define TEST_DT_IDX_combo_1_keys_0        KANA_TE
#define TEST_DT_IDX_combo_1_keys_1        KANA_HANDAKUTEN_R
#define TEST_DT_IDX_combo_1_keys_2        KANA_I
#define TEST_DT_HAS_combo_1_result        1
#define TEST_DT_PROP_combo_1_result       KANA_TI2
#define TEST_DT_HAS_combo_1_bindings      0
#define TEST_DT_HAS_combo_1_match_mode    0

#define TEST_DT_PARENT_combo_2 cset_0
#define TEST_DT_LEN_combo_2_keys          2
#define TEST_DT_HASIDX_combo_2_keys_0     1
#define TEST_DT_HASIDX_combo_2_keys_1     1
#define TEST_DT_HASIDX_combo_2_keys_2     0
#define TEST_DT_IDX_combo_2_keys_0        KANA_NU
#define TEST_DT_IDX_combo_2_keys_1        KANA_NE
#define TEST_DT_HAS_combo_2_result        0
#define TEST_DT_HAS_combo_2_bindings      1
#define TEST_DT_LEN_combo_2_bindings      1
#define TEST_DT_BINDING_combo_2_0         { .behavior_dev = "cdis_src", .param1 = 0, .param2 = 0 }
#define TEST_DT_HAS_combo_2_match_mode    1
#define TEST_DT_PROP_combo_2_match_mode   1 /* unshifted-only */

/* cset_1: separate combo set (KANA_HE + KANA_HO -> KANA_PO) not enabled on layer 2 or 3 */
#define TEST_DT_PARENT_combo_3 cset_1
#define TEST_DT_LEN_combo_3_keys          2
#define TEST_DT_HASIDX_combo_3_keys_0     1
#define TEST_DT_HASIDX_combo_3_keys_1     1
#define TEST_DT_HASIDX_combo_3_keys_2     0
#define TEST_DT_IDX_combo_3_keys_0        KANA_HE
#define TEST_DT_IDX_combo_3_keys_1        KANA_HO
#define TEST_DT_HAS_combo_3_result        1
#define TEST_DT_PROP_combo_3_result       KANA_PO
#define TEST_DT_HAS_combo_3_bindings      0
#define TEST_DT_HAS_combo_3_match_mode    0

/* cset_2: override set (set_id=2, listed before cset_0 on layer 4)
 *  - combo_4: MO + NO -> MA (overrides cset_0's NO + MO -> ME)
 *  - combo_5: I + TE + HANDAKUTEN_R -> KANA_NONE (cancels cset_0's 3-key combo_1) */
#define TEST_DT_PARENT_combo_4 cset_2
#define TEST_DT_LEN_combo_4_keys          2
#define TEST_DT_HASIDX_combo_4_keys_0     1
#define TEST_DT_HASIDX_combo_4_keys_1     1
#define TEST_DT_HASIDX_combo_4_keys_2     0
#define TEST_DT_IDX_combo_4_keys_0        KANA_MO
#define TEST_DT_IDX_combo_4_keys_1        KANA_NO
#define TEST_DT_HAS_combo_4_result        1
#define TEST_DT_PROP_combo_4_result       KANA_MA
#define TEST_DT_HAS_combo_4_bindings      0
#define TEST_DT_HAS_combo_4_match_mode    0

#define TEST_DT_PARENT_combo_5 cset_2
#define TEST_DT_LEN_combo_5_keys          3
#define TEST_DT_HASIDX_combo_5_keys_0     1
#define TEST_DT_HASIDX_combo_5_keys_1     1
#define TEST_DT_HASIDX_combo_5_keys_2     1
#define TEST_DT_IDX_combo_5_keys_0        KANA_I
#define TEST_DT_IDX_combo_5_keys_1        KANA_TE
#define TEST_DT_IDX_combo_5_keys_2        KANA_HANDAKUTEN_R
#define TEST_DT_HAS_combo_5_result        1
#define TEST_DT_PROP_combo_5_result       KANA_NONE
#define TEST_DT_HAS_combo_5_bindings      0
#define TEST_DT_HAS_combo_5_match_mode    0

/* ── zmk,chord-input-layout (3 layouts: layer 2 cset_0, layer 3 oneshot, layer 4 cset_2 > cset_0) */
#define TEST_DT_NUM_zmk_chord_input_layout 3
#define TEST_DT_FOREACH_zmk_chord_input_layout(fn) fn(0) fn(1) fn(2)
#define TEST_DT_NODE_zmk_chord_input_layout_0 lay_0
#define TEST_DT_NODE_zmk_chord_input_layout_1 lay_1
#define TEST_DT_NODE_zmk_chord_input_layout_2 lay_2

/* lay_0: layer 2 (CHORDIS_TEST_LAYER), continuous, combo-sets = <&cset_0> */
#define TEST_DT_HAS_lay_0_layers                             1
#define TEST_DT_LEN_lay_0_layers                             1
#define TEST_DT_FOREACH_ELEM_lay_0_layers(node, prop, fn)    fn(node, prop, 0)
#define TEST_DT_IDX_lay_0_layers_0                           2
#define TEST_DT_HAS_lay_0_combo_sets                         1
#define TEST_DT_FOREACH_ELEM_lay_0_combo_sets(node, prop, fn) fn(node, prop, 0)
#define TEST_DT_IDX_lay_0_combo_sets_0                       cset_0
#define TEST_DT_HAS_lay_0_timeout_ms                         0
#define TEST_DT_HAS_lay_0_combo_timeout_ms                   0
#define TEST_DT_HAS_lay_0_combo_max_gap_ms                   0
#define TEST_DT_HAS_lay_0_combo_sequential_ratio_threshold   0
#define TEST_DT_HAS_lay_0_combo_sequential_min_overlap_ms    0
#define TEST_DT_HAS_lay_0_default_combo_match_mode           0
#define TEST_DT_HAS_lay_0_combo_commit_mode                  0
#define TEST_DT_HAS_lay_0_sequential_ratio_threshold         0
#define TEST_DT_HAS_lay_0_sequential_min_overlap_ms          0
#define TEST_DT_HAS_lay_0_thumb_shift_mode                   1
#define TEST_DT_PROP_lay_0_thumb_shift_mode                  0 /* continuous */
#define TEST_DT_HAS_lay_0_thumb_watchdog_ms                  0
#define TEST_DT_HAS_lay_0_default_hold_tap_flavor            0
#define TEST_DT_HAS_lay_0_default_hold_trigger_on_release    0
#define TEST_DT_HAS_lay_0_default_tapping_term_ms            0
#define TEST_DT_HAS_lay_0_default_quick_tap_ms               0
#define TEST_DT_HAS_lay_0_default_require_prior_idle_ms      0
#define TEST_DT_HAS_lay_0_hold_after_partner_release_ms      0

/* lay_1: layer 3 (CHORDIS_TEST_LAYER_ALT), oneshot, no combo-sets, timeout=60, tt=140 */
#define TEST_DT_HAS_lay_1_layers                             1
#define TEST_DT_LEN_lay_1_layers                             1
#define TEST_DT_FOREACH_ELEM_lay_1_layers(node, prop, fn)    fn(node, prop, 0)
#define TEST_DT_IDX_lay_1_layers_0                           3
#define TEST_DT_HAS_lay_1_combo_sets                         0
#define TEST_DT_HAS_lay_1_timeout_ms                         1
#define TEST_DT_PROP_lay_1_timeout_ms                        60
#define TEST_DT_HAS_lay_1_combo_timeout_ms                   0
#define TEST_DT_HAS_lay_1_combo_max_gap_ms                   0
#define TEST_DT_HAS_lay_1_combo_sequential_ratio_threshold   0
#define TEST_DT_HAS_lay_1_combo_sequential_min_overlap_ms    0
#define TEST_DT_HAS_lay_1_default_combo_match_mode           0
#define TEST_DT_HAS_lay_1_combo_commit_mode                  0
#define TEST_DT_HAS_lay_1_sequential_ratio_threshold         0
#define TEST_DT_HAS_lay_1_sequential_min_overlap_ms          0
#define TEST_DT_HAS_lay_1_thumb_shift_mode                   1
#define TEST_DT_PROP_lay_1_thumb_shift_mode                  1 /* oneshot */
#define TEST_DT_HAS_lay_1_thumb_watchdog_ms                  0
#define TEST_DT_HAS_lay_1_default_hold_tap_flavor            0
#define TEST_DT_HAS_lay_1_default_hold_trigger_on_release    0
#define TEST_DT_HAS_lay_1_default_tapping_term_ms            1
#define TEST_DT_PROP_lay_1_default_tapping_term_ms           140
#define TEST_DT_HAS_lay_1_default_quick_tap_ms               0
#define TEST_DT_HAS_lay_1_default_require_prior_idle_ms      0
#define TEST_DT_HAS_lay_1_hold_after_partner_release_ms      0

/* lay_2: layer 4 (CHORDIS_TEST_LAYER_OVERRIDE), continuous, combo-sets = <&cset_2 &cset_0> */
#define TEST_DT_HAS_lay_2_layers                             1
#define TEST_DT_LEN_lay_2_layers                             1
#define TEST_DT_FOREACH_ELEM_lay_2_layers(node, prop, fn)    fn(node, prop, 0)
#define TEST_DT_IDX_lay_2_layers_0                           4
#define TEST_DT_HAS_lay_2_combo_sets                         1
#define TEST_DT_FOREACH_ELEM_lay_2_combo_sets(node, prop, fn) \
    fn(node, prop, 0) fn(node, prop, 1)
#define TEST_DT_IDX_lay_2_combo_sets_0                       cset_2
#define TEST_DT_IDX_lay_2_combo_sets_1                       cset_0
#define TEST_DT_HAS_lay_2_timeout_ms                         0
#define TEST_DT_HAS_lay_2_combo_timeout_ms                   0
#define TEST_DT_HAS_lay_2_combo_max_gap_ms                   0
#define TEST_DT_HAS_lay_2_combo_sequential_ratio_threshold   0
#define TEST_DT_HAS_lay_2_combo_sequential_min_overlap_ms    0
#define TEST_DT_HAS_lay_2_default_combo_match_mode           0
#define TEST_DT_HAS_lay_2_combo_commit_mode                  1
#define TEST_DT_PROP_lay_2_combo_commit_mode                 1 /* on-press */
#define TEST_DT_HAS_lay_2_sequential_ratio_threshold         0
#define TEST_DT_HAS_lay_2_sequential_min_overlap_ms          0
#define TEST_DT_HAS_lay_2_thumb_shift_mode                   1
#define TEST_DT_PROP_lay_2_thumb_shift_mode                  0 /* continuous */
#define TEST_DT_HAS_lay_2_thumb_watchdog_ms                  0
#define TEST_DT_HAS_lay_2_default_hold_tap_flavor            0
#define TEST_DT_HAS_lay_2_default_hold_trigger_on_release    0
#define TEST_DT_HAS_lay_2_default_tapping_term_ms            0
#define TEST_DT_HAS_lay_2_default_quick_tap_ms               0
#define TEST_DT_HAS_lay_2_default_require_prior_idle_ms      0
#define TEST_DT_HAS_lay_2_hold_after_partner_release_ms      0
