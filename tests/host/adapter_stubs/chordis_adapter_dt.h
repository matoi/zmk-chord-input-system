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

#define DT_NODE_HAS_PROP(node, prop)      CDIS_CAT4(TEST_DT_HAS_, node, _, prop)
#define DT_INST_NODE_HAS_PROP(n, prop)    DT_NODE_HAS_PROP(DT_DRV_INST(n), prop)
#define DT_PROP(node, prop)               CDIS_CAT4(TEST_DT_PROP_, node, _, prop)
#define DT_INST_PROP(n, prop)             DT_PROP(DT_DRV_INST(n), prop)
#define DT_PROP_LEN(node, prop)           CDIS_CAT4(TEST_DT_LEN_, node, _, prop)
#define DT_INST_PROP_LEN(n, prop)         DT_PROP_LEN(DT_DRV_INST(n), prop)
#define DT_PROP_BY_IDX(node, prop, idx)   CDIS_CAT6(TEST_DT_IDX_, node, _, prop, _, idx)
#define DT_INST_PROP_BY_IDX(n, prop, idx) DT_PROP_BY_IDX(DT_DRV_INST(n), prop, idx)
#define DT_INST_PROP_HAS_IDX(n, prop, idx) \
    CDIS_CAT6(TEST_DT_HASIDX_, DT_DRV_INST(n), _, prop, _, idx)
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
#define TEST_DT_DEVGET_ext_pt_0           (&mock_ext_pt_provider)

/* ── zmk,chord-input-config (1 instance) ────────────────────── */
#define TEST_DT_NUM_zmk_chord_input_config 1
#define TEST_DT_NODE_zmk_chord_input_config_0 cfg_0
#define TEST_DT_PROP_cfg_0_timeout_ms                    100
#define TEST_DT_PROP_cfg_0_combo_timeout_ms              300
#define TEST_DT_HAS_cfg_0_combo_max_gap_ms               0
#define TEST_DT_HAS_cfg_0_combo_sequential_ratio_threshold 0
#define TEST_DT_HAS_cfg_0_combo_sequential_min_overlap_ms 0
#define TEST_DT_HAS_cfg_0_default_combo_match_mode       0
#define TEST_DT_PROP_cfg_0_sequential_ratio_threshold    2
#define TEST_DT_PROP_cfg_0_sequential_min_overlap_ms     20
#define TEST_DT_PROP_cfg_0_thumb_watchdog_ms             5000
#define TEST_DT_PROP_cfg_0_default_tapping_term_ms       200
#define TEST_DT_PROP_cfg_0_default_quick_tap_ms          0
#define TEST_DT_PROP_cfg_0_default_require_prior_idle_ms 0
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

/* ── zmk,behavior-chord-input (2 instances: plain + HT) ─────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_behavior_chord_input_0 cdis_0
#define TEST_DT_NODE_zmk_behavior_chord_input_1 cdis_1

#define TEST_DT_DEVNAME_cdis_0 "cdis_plain"
#define TEST_DT_LEN_cdis_0_kana 3
#define TEST_DT_HASIDX_cdis_0_kana_0 1
#define TEST_DT_HASIDX_cdis_0_kana_1 1
#define TEST_DT_HASIDX_cdis_0_kana_2 1
#define TEST_DT_HASIDX_cdis_0_kana_3 0
#define TEST_DT_HASIDX_cdis_0_kana_4 0
#define TEST_DT_IDX_cdis_0_kana_0 KANA_KA
#define TEST_DT_IDX_cdis_0_kana_1 KANA_GA
#define TEST_DT_IDX_cdis_0_kana_2 KANA_KI
#define TEST_DT_HAS_cdis_0_hold_behavior 0
#define TEST_DT_HAS_cdis_0_hold_param    0
#define TEST_DT_HAS_cdis_0_tapping_term_ms 0
#define TEST_DT_HAS_cdis_0_quick_tap_ms 0
#define TEST_DT_HAS_cdis_0_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_0_hold_after_partner_release_ms 0
#define TEST_DT_LEN_cdis_0_hold_required_key_positions 0
#define TEST_DT_PROP_cdis_0_hold_required_key_positions {}

#define TEST_DT_DEVNAME_cdis_1 "cdis_ht"
#define TEST_DT_LEN_cdis_1_kana 3
#define TEST_DT_HASIDX_cdis_1_kana_0 1
#define TEST_DT_HASIDX_cdis_1_kana_1 1
#define TEST_DT_HASIDX_cdis_1_kana_2 1
#define TEST_DT_HASIDX_cdis_1_kana_3 0
#define TEST_DT_HASIDX_cdis_1_kana_4 0
#define TEST_DT_IDX_cdis_1_kana_0 KANA_SA
#define TEST_DT_IDX_cdis_1_kana_1 KANA_ZA
#define TEST_DT_IDX_cdis_1_kana_2 KANA_SI
#define TEST_DT_HAS_cdis_1_hold_behavior 1
#define TEST_DT_PROP_cdis_1_hold_behavior dev_kp
#define TEST_DT_HAS_cdis_1_hold_param    1
#define TEST_DT_PROP_cdis_1_hold_param   LSHFT
#define TEST_DT_HAS_cdis_1_tapping_term_ms 1
#define TEST_DT_PROP_cdis_1_tapping_term_ms 180
#define TEST_DT_HAS_cdis_1_quick_tap_ms 0
#define TEST_DT_HAS_cdis_1_require_prior_idle_ms 0
#define TEST_DT_HAS_cdis_1_hold_after_partner_release_ms 0
#define TEST_DT_LEN_cdis_1_hold_required_key_positions 2
#define TEST_DT_PROP_cdis_1_hold_required_key_positions { 20, 21 }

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

/* ── zmk,chord-input-source (4 instances) ───────────────────── */
#define TEST_DT_NUM_zmk_chord_input_source 4
#define TEST_DT_FOREACH_zmk_chord_input_source(fn) fn(0) fn(1) fn(2) fn(3)
#define TEST_DT_NODE_zmk_chord_input_source_0 src_0
#define TEST_DT_NODE_zmk_chord_input_source_1 src_1
#define TEST_DT_NODE_zmk_chord_input_source_2 src_2
#define TEST_DT_NODE_zmk_chord_input_source_3 src_3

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

/* ── zmk,behavior-chord-input-source (1 instance) ───────────── */
#define TEST_DT_FOREACH_zmk_behavior_chord_input_source(fn) fn(0)
#define TEST_DT_NODE_zmk_behavior_chord_input_source_0 csrc_0
#define TEST_DT_DEVNAME_csrc_0 "cdis_src"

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

/* ── zmk,chord-input-char-combo (2 instances: 2-key + direct 3-key) */
#define TEST_DT_NUM_zmk_chord_input_char_combo 2
#define TEST_DT_FOREACH_zmk_chord_input_char_combo(fn) fn(0) fn(1)
#define TEST_DT_NODE_zmk_chord_input_char_combo_0 combo_0
#define TEST_DT_NODE_zmk_chord_input_char_combo_1 combo_1

#define TEST_DT_PROP_combo_0_kana_a     KANA_NO
#define TEST_DT_PROP_combo_0_kana_b     KANA_MO
#define TEST_DT_HAS_combo_0_kana_c      0
#define TEST_DT_PROP_combo_0_result     KANA_ME
#define TEST_DT_HAS_combo_0_match_mode  0

#define TEST_DT_PROP_combo_1_kana_a     KANA_TE
#define TEST_DT_PROP_combo_1_kana_b     KANA_HANDAKUTEN_R
#define TEST_DT_HAS_combo_1_kana_c      1
#define TEST_DT_PROP_combo_1_kana_c     KANA_I
#define TEST_DT_PROP_combo_1_result     KANA_TI2
#define TEST_DT_HAS_combo_1_match_mode  0
