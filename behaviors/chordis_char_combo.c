/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Chordis character combo sets (`zmk,chord-input-combo-set`) and per-layout
 * configurations (`zmk,chord-input-layout`) generated directly in Flash
 * (RODATA). Passing const tables directly to the engine avoids duplicating
 * immutable DT configuration in RAM.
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

#define CDIS_COMBO_CAT2_(a, b) a##b
#define CDIS_COMBO_CAT2(a, b)  CDIS_COMBO_CAT2_(a, b)

/* ── Character combo sets (`zmk,chord-input-combo-set`) ───────────────── */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set)

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT zmk_chord_input_combo_set

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zmk_chord_input_combo_set) <= CHORDIS_MAX_COMBO_SETS,
             "number of enabled zmk,chord-input-combo-set nodes exceeds CHORDIS_MAX_COMBO_SETS (32)");

/* Map each enabled combo-set node_id token to a dense set_id in 0..31. */
#define _CSET_ID_ENUM_INST(n)                                                                      \
    enum { CDIS_COMBO_CAT2(_cdis_cset_id_, DT_INST(n, zmk_chord_input_combo_set)) = (n) };

DT_INST_FOREACH_STATUS_OKAY(_CSET_ID_ENUM_INST)

#define _COMBO_CHILD_HAS_RESULT(child)   DT_NODE_HAS_PROP(child, result)
#define _COMBO_CHILD_HAS_BINDINGS(child) DT_NODE_HAS_PROP(child, bindings)

#define _VALIDATE_COMBO_CHILD(child)                                                               \
    BUILD_ASSERT(DT_PROP_LEN(child, keys) >= 2 && DT_PROP_LEN(child, keys) <= 3,                   \
                 "chord-input combo keys must contain 2 or 3 entries");                            \
    BUILD_ASSERT(_COMBO_CHILD_HAS_RESULT(child) != _COMBO_CHILD_HAS_BINDINGS(child),               \
                 "chord-input combo must specify exactly one of result or bindings");              \
    BUILD_ASSERT(COND_CODE_1(_COMBO_CHILD_HAS_BINDINGS(child),                                     \
                             (DT_PROP_LEN(child, bindings) == 1), (1)),                            \
                 "chord-input combo bindings must contain exactly 1 entry");

#define _VALIDATE_CSET_INST(n)                                                                     \
    DT_INST_FOREACH_CHILD_STATUS_OKAY(n, _VALIDATE_COMBO_CHILD)

DT_INST_FOREACH_STATUS_OKAY(_VALIDATE_CSET_INST)

#define _COMBO_CHILD_MATCH_MODE(child)                                                             \
    COND_CODE_1(                                                                                   \
        DT_NODE_HAS_PROP(child, match_mode),                                                       \
        ((enum chordis_combo_match_mode)(DT_ENUM_IDX(child, match_mode) + 1)),                     \
        (CHORDIS_COMBO_MATCH_INHERIT))

/* Assign sequential compile-time indices 0..N-1 to binding-result combos. */
#define _CB_CHILD_ENUM(child)                                                                      \
    COND_CODE_1(_COMBO_CHILD_HAS_BINDINGS(child),                                                  \
                (CDIS_COMBO_CAT2(_cdis_cb_idx_, child),), ())
#define _CB_SET_ENUM(n) DT_INST_FOREACH_CHILD_STATUS_OKAY(n, _CB_CHILD_ENUM)

enum {
    DT_INST_FOREACH_STATUS_OKAY(_CB_SET_ENUM)
    _cdis_cb_idx_count
};

BUILD_ASSERT((size_t)_cdis_cb_idx_count <= (size_t)CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS,
             "CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS is smaller than the "
             "number of enabled binding-result combo nodes");

/* Leading sentinel keeps the array valid ISO C11 when 0 binding combos exist. */
#define _CB_CHILD_BINDING(child)                                                                   \
    COND_CODE_1(_COMBO_CHILD_HAS_BINDINGS(child),                                                  \
                (ZMK_KEYMAP_EXTRACT_BINDING(0, child),), ())
#define _CB_SET_BINDING(n) DT_INST_FOREACH_CHILD_STATUS_OKAY(n, _CB_CHILD_BINDING)

static const struct zmk_behavior_binding dt_combo_bindings[] = {
    { .behavior_dev = NULL, .param1 = 0, .param2 = 0 },
    DT_INST_FOREACH_STATUS_OKAY(_CB_SET_BINDING)
};

BUILD_ASSERT(ARRAY_SIZE(dt_combo_bindings) - 1u == (size_t)_cdis_cb_idx_count,
             "combo binding enum count mismatch");

#define _COMBO_CHILD_RESULT_EXPR(child)                                                            \
    COND_CODE_1(_COMBO_CHILD_HAS_BINDINGS(child),                                                  \
                ((uint32_t)(CHORDIS_COMBO_BINDING_BASE + CDIS_COMBO_CAT2(_cdis_cb_idx_, child))),  \
                ((uint32_t)DT_PROP(child, result)))

#define _COMBO_CHILD_KEY2(child)                                                                   \
    COND_CODE_1(DT_PROP_HAS_IDX(child, keys, 2),                                                   \
                ((uint32_t)DT_PROP_BY_IDX(child, keys, 2)),                                        \
                ((uint32_t)KANA_NONE))

#define _COMBO_CHILD_ENTRY(child)                                                                  \
    {                                                                                              \
        .kana_a = (uint32_t)DT_PROP_BY_IDX(child, keys, 0),                                        \
        .kana_b = (uint32_t)DT_PROP_BY_IDX(child, keys, 1),                                        \
        .kana_c = _COMBO_CHILD_KEY2(child),                                                        \
        .result = _COMBO_CHILD_RESULT_EXPR(child),                                                 \
        .match_mode = (uint8_t)_COMBO_CHILD_MATCH_MODE(child),                                     \
        .set_id = (uint8_t)CDIS_COMBO_CAT2(_cdis_cset_id_, DT_PARENT(child)),                      \
    },

#define _CSET_ENTRIES(n) DT_INST_FOREACH_CHILD_STATUS_OKAY(n, _COMBO_CHILD_ENTRY)

/* Leading sentinel keeps the array valid ISO C11 when all combo sets are empty. */
static const struct chordis_char_combo_entry dt_char_combos[] = {
    { .kana_a = KANA_NONE, .kana_b = KANA_NONE, .kana_c = KANA_NONE,
      .result = KANA_NONE, .match_mode = CHORDIS_COMBO_MATCH_INHERIT, .set_id = 0 },
    DT_INST_FOREACH_STATUS_OKAY(_CSET_ENTRIES)
};

#define CDIS_DT_CHAR_COMBO_COUNT (ARRAY_SIZE(dt_char_combos) - 1u)
#define CDIS_DT_COMBO_BM_WORDS   ((CDIS_DT_CHAR_COMBO_COUNT + 31u) / 32u)
#define CDIS_DT_COMBO_BM_ALLOC   (CDIS_DT_COMBO_BM_WORDS > 0u ? CDIS_DT_COMBO_BM_WORDS : 1u)

BUILD_ASSERT(CDIS_DT_CHAR_COMBO_COUNT <= (size_t)CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS,
             "CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS is smaller than the "
             "number of enabled combo entries across all zmk,chord-input-combo-set nodes");

/* Compile-time exact-sized RAM bitmaps for the compiled DT combo table. */
static uint32_t dt_effective_combo_bm[CDIS_DT_COMBO_BM_ALLOC];
static uint32_t dt_chain_stage1_combo_bm[CDIS_DT_COMBO_BM_ALLOC];
static uint32_t dt_direct_triple_combo_bm[CDIS_DT_COMBO_BM_ALLOC];

#endif /* DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set) */

/* ── Per-layout configurations (`zmk,chord-input-layout`) ─────────────── */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_layout)

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT zmk_chord_input_layout

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zmk_chord_input_layout) <= CHORDIS_MAX_LAYOUTS,
             "number of enabled zmk,chord-input-layout nodes exceeds CHORDIS_MAX_LAYOUTS (8)");

#ifdef ZMK_KEYMAP_LAYERS_LEN
/* Evaluate ZMK_KEYMAP_LAYERS_LEN once outside DT_FOREACH_* to avoid blue-paint. */
enum { CDIS_LAY_KEYMAP_LAYERS_LEN_CONST = (int)(ZMK_KEYMAP_LAYERS_LEN) };
#define _LAY_LAYER_MAX_BOUND CDIS_LAY_KEYMAP_LAYERS_LEN_CONST
#else
#define _LAY_LAYER_MAX_BOUND 32
#endif

/* Global fallback expressions inherited when a layout omits a property. */
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_config)
#define _GCFG_NODE DT_INST(0, zmk_chord_input_config)
#define _GCFG_PROP_OR(prop, def) DT_PROP_OR(_GCFG_NODE, prop, def)
#define _GCFG_THUMB_SHIFT_MODE                                                                     \
    COND_CODE_1(DT_NODE_HAS_PROP(_GCFG_NODE, thumb_shift_mode),                                    \
                ((enum chordis_thumb_shift_mode)DT_ENUM_IDX(_GCFG_NODE, thumb_shift_mode)),        \
                (CHORDIS_THUMB_SHIFT_CONTINUOUS))
#define _GCFG_DEFAULT_COMBO_MATCH_MODE                                                             \
    COND_CODE_1(DT_NODE_HAS_PROP(_GCFG_NODE, default_combo_match_mode),                            \
                ((enum chordis_combo_match_mode)(                                                  \
                    DT_ENUM_IDX(_GCFG_NODE, default_combo_match_mode) + 1)),                       \
                (CHORDIS_COMBO_MATCH_ANY_FACE))
#define _GCFG_COMBO_COMMIT_MODE                                                                    \
    COND_CODE_1(DT_NODE_HAS_PROP(_GCFG_NODE, combo_commit_mode),                                   \
                ((enum chordis_combo_commit_mode)DT_ENUM_IDX(_GCFG_NODE, combo_commit_mode)),      \
                (CHORDIS_COMBO_COMMIT_ON_RELEASE))
#define _GCFG_DEFAULT_HT_FLAVOR                                                                    \
    COND_CODE_1(DT_NODE_HAS_PROP(_GCFG_NODE, default_hold_tap_flavor),                             \
                ((enum chordis_ht_flavor)(                                                         \
                    DT_ENUM_IDX(_GCFG_NODE, default_hold_tap_flavor) + 1)),                        \
                (CHORDIS_HT_FLAVOR_BALANCED))
#define _GCFG_HOLD_TRIGGER_ON_RELEASE                                                              \
    DT_PROP_OR(_GCFG_NODE, default_hold_trigger_on_release, false)
#else
#define _GCFG_PROP_OR(prop, def)       (def)
#define _GCFG_THUMB_SHIFT_MODE         CHORDIS_THUMB_SHIFT_CONTINUOUS
#define _GCFG_DEFAULT_COMBO_MATCH_MODE CHORDIS_COMBO_MATCH_ANY_FACE
#define _GCFG_COMBO_COMMIT_MODE        CHORDIS_COMBO_COMMIT_ON_RELEASE
#define _GCFG_DEFAULT_HT_FLAVOR        CHORDIS_HT_FLAVOR_BALANCED
#define _GCFG_HOLD_TRIGGER_ON_RELEASE  false
#endif

#define _LAY_PROP(n, prop, def)                                                                    \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, prop),                                                    \
                (DT_INST_PROP(n, prop)),                                                           \
                (_GCFG_PROP_OR(prop, def)))

#define _LAY_THUMB_SHIFT_MODE(n)                                                                   \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, thumb_shift_mode),                                        \
                ((enum chordis_thumb_shift_mode)DT_ENUM_IDX(DT_DRV_INST(n), thumb_shift_mode)),    \
                (_GCFG_THUMB_SHIFT_MODE))

#define _LAY_DEFAULT_COMBO_MATCH_MODE(n)                                                           \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, default_combo_match_mode),                                \
                ((enum chordis_combo_match_mode)(                                                  \
                    DT_ENUM_IDX(DT_DRV_INST(n), default_combo_match_mode) + 1)),                   \
                (_GCFG_DEFAULT_COMBO_MATCH_MODE))

#define _LAY_COMBO_COMMIT_MODE(n)                                                                  \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, combo_commit_mode),                                       \
                ((enum chordis_combo_commit_mode)DT_ENUM_IDX(DT_DRV_INST(n), combo_commit_mode)),  \
                (_GCFG_COMBO_COMMIT_MODE))

#define _LAY_DEFAULT_HT_FLAVOR(n)                                                                  \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, default_hold_tap_flavor),                                 \
                ((enum chordis_ht_flavor)(                                                         \
                    DT_ENUM_IDX(DT_DRV_INST(n), default_hold_tap_flavor) + 1)),                    \
                (_GCFG_DEFAULT_HT_FLAVOR))

#define _LAY_ASSERT_RANGE(n, prop, def, min_val, max_val)                                          \
    BUILD_ASSERT(_LAY_PROP(n, prop, def) >= (min_val) &&                                           \
                     _LAY_PROP(n, prop, def) <= (max_val),                                         \
                 "zmk,chord-input-layout " #prop " is outside its supported range");

#define _LAY_ASSERT_LAYER_ELEM(node_id, prop, idx)                                                 \
    BUILD_ASSERT(DT_PROP_BY_IDX(node_id, prop, idx) > 0 &&                                         \
                     DT_PROP_BY_IDX(node_id, prop, idx) < 32 &&                                    \
                     DT_PROP_BY_IDX(node_id, prop, idx) < _LAY_LAYER_MAX_BOUND,                    \
                 "zmk,chord-input-layout layer must be > 0, < 32, and within keymap layers");      \
    enum { CDIS_COMBO_CAT2(_cdis_layout_unique_layer_, DT_PROP_BY_IDX(node_id, prop, idx)) = 0 };

#define _LAY_LAYER_MASK_ELEM(node_id, prop, idx)                                                   \
    | (1u << (unsigned)DT_PROP_BY_IDX(node_id, prop, idx))

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set)
#define _LAY_ASSERT_CSET_ELEM(node_id, prop, idx)                                                  \
    BUILD_ASSERT(DT_NODE_HAS_COMPAT(DT_PHANDLE_BY_IDX(node_id, prop, idx),                         \
                                    zmk_chord_input_combo_set),                                    \
                 "zmk,chord-input-layout combo-sets entries must be zmk,chord-input-combo-set");   \
    BUILD_ASSERT(DT_NODE_HAS_STATUS(DT_PHANDLE_BY_IDX(node_id, prop, idx), okay),                  \
                 "zmk,chord-input-layout combo-sets entry must have status = \"okay\"");

#define _LAY_CSET_MASK_ELEM(node_id, prop, idx)                                                    \
    | (1u << (unsigned)CDIS_COMBO_CAT2(_cdis_cset_id_, DT_PHANDLE_BY_IDX(node_id, prop, idx)))

#define _LAY_CSET_ID_ELEM(node_id, prop, idx)                                                      \
    (uint8_t)CDIS_COMBO_CAT2(_cdis_cset_id_, DT_PHANDLE_BY_IDX(node_id, prop, idx)),
#else
#define _LAY_ASSERT_CSET_ELEM(node_id, prop, idx)                                                  \
    BUILD_ASSERT(0, "zmk,chord-input-layout references combo-sets but no okay "                    \
                    "zmk,chord-input-combo-set node exists");
#define _LAY_CSET_MASK_ELEM(node_id, prop, idx) | 0u
#endif

#define _VALIDATE_LAY_INST(n)                                                                      \
    BUILD_ASSERT(DT_INST_NODE_HAS_PROP(n, layers) && DT_INST_PROP_LEN(n, layers) > 0,              \
                 "zmk,chord-input-layout must specify a non-empty layers property");               \
    DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), layers, _LAY_ASSERT_LAYER_ELEM)                           \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, combo_sets),                                              \
                (DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), combo_sets, _LAY_ASSERT_CSET_ELEM)), ())     \
    _LAY_ASSERT_RANGE(n, timeout_ms, 100, 1, 300)                                                  \
    _LAY_ASSERT_RANGE(n, combo_timeout_ms, 300, 1, 1000)                                           \
    _LAY_ASSERT_RANGE(n, combo_max_gap_ms, 0, 0, 1000)                                             \
    _LAY_ASSERT_RANGE(n, combo_sequential_ratio_threshold, 1, 0, 5)                                \
    _LAY_ASSERT_RANGE(n, combo_sequential_min_overlap_ms, 20, 0, 500)                              \
    _LAY_ASSERT_RANGE(n, sequential_ratio_threshold, 2, 1, 5)                                      \
    _LAY_ASSERT_RANGE(n, sequential_min_overlap_ms, 20, 0, 500)                                    \
    _LAY_ASSERT_RANGE(n, thumb_watchdog_ms, 5000, 1000, 60000)                                     \
    _LAY_ASSERT_RANGE(n, default_tapping_term_ms, 200, 1, 60000)                                   \
    _LAY_ASSERT_RANGE(n, default_quick_tap_ms, 0, 0, 60000)                                        \
    _LAY_ASSERT_RANGE(n, default_require_prior_idle_ms, 0, 0, 60000)                               \
    _LAY_ASSERT_RANGE(n, hold_after_partner_release_ms, 30, 0, 60000)

DT_INST_FOREACH_STATUS_OKAY(_VALIDATE_LAY_INST)

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set)
#define _LAY_DEFINE_CSET_ORDER(n)                                                                  \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, combo_sets),                                              \
                (static const uint8_t CDIS_COMBO_CAT2(dt_lay_csets_, n)[] = {                      \
                     DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), combo_sets, _LAY_CSET_ID_ELEM)           \
                 };                                                                                \
                 BUILD_ASSERT(ARRAY_SIZE(CDIS_COMBO_CAT2(dt_lay_csets_, n)) <= 255u,               \
                              "zmk,chord-input-layout combo-sets exceeds 255 entries");),          \
                ())

DT_INST_FOREACH_STATUS_OKAY(_LAY_DEFINE_CSET_ORDER)

#define _LAY_CSET_ORDER_PTR(n)                                                                     \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, combo_sets),                                              \
                (CDIS_COMBO_CAT2(dt_lay_csets_, n)), (NULL))
#define _LAY_CSET_ORDER_LEN(n)                                                                     \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, combo_sets),                                              \
                ((uint8_t)ARRAY_SIZE(CDIS_COMBO_CAT2(dt_lay_csets_, n))), (0u))
#else
#define _LAY_CSET_ORDER_PTR(n) NULL
#define _LAY_CSET_ORDER_LEN(n) 0u
#endif

#define _LAY_ENTRY(n)                                                                              \
    {                                                                                              \
        .layer_mask =                                                                              \
            (0u DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), layers, _LAY_LAYER_MASK_ELEM)),               \
        .combo_set_mask = COND_CODE_1(                                                             \
            DT_INST_NODE_HAS_PROP(n, combo_sets),                                                  \
            (0u DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), combo_sets, _LAY_CSET_MASK_ELEM)), (0u)),     \
        .combo_set_order = _LAY_CSET_ORDER_PTR(n),                                                 \
        .combo_set_count = _LAY_CSET_ORDER_LEN(n),                                                 \
        .timing = {                                                                                \
            .timeout_ms = (uint32_t)_LAY_PROP(n, timeout_ms, 100),                                 \
            .combo_timeout_ms = (uint32_t)_LAY_PROP(n, combo_timeout_ms, 300),                     \
            .combo_max_gap_ms = (uint32_t)_LAY_PROP(n, combo_max_gap_ms, 0),                       \
            .combo_sequential_ratio_threshold =                                                    \
                (uint32_t)_LAY_PROP(n, combo_sequential_ratio_threshold, 1),                       \
            .combo_sequential_min_overlap_ms =                                                     \
                (uint32_t)_LAY_PROP(n, combo_sequential_min_overlap_ms, 20),                       \
            .sequential_ratio_threshold = (uint32_t)_LAY_PROP(n, sequential_ratio_threshold, 2),   \
            .sequential_min_overlap_ms = (uint32_t)_LAY_PROP(n, sequential_min_overlap_ms, 20),    \
            .thumb_shift_mode = _LAY_THUMB_SHIFT_MODE(n),                                          \
            .thumb_watchdog_ms = (uint32_t)_LAY_PROP(n, thumb_watchdog_ms, 5000),                  \
            .default_combo_match_mode = _LAY_DEFAULT_COMBO_MATCH_MODE(n),                          \
            .combo_commit_mode = _LAY_COMBO_COMMIT_MODE(n),                                        \
            .default_ht_flavor = _LAY_DEFAULT_HT_FLAVOR(n),                                        \
            .default_hold_trigger_on_release =                                                     \
                DT_INST_PROP_OR(n, default_hold_trigger_on_release, false) ||                      \
                _GCFG_HOLD_TRIGGER_ON_RELEASE,                                                     \
            .default_tapping_term_ms = (uint32_t)_LAY_PROP(n, default_tapping_term_ms, 200),       \
            .default_quick_tap_ms = (uint32_t)_LAY_PROP(n, default_quick_tap_ms, 0),               \
            .default_require_prior_idle_ms =                                                       \
                (uint32_t)_LAY_PROP(n, default_require_prior_idle_ms, 0),                          \
            .hold_after_partner_release_ms =                                                       \
                (uint32_t)_LAY_PROP(n, hold_after_partner_release_ms, 30),                         \
        },                                                                                         \
    },

static const struct chordis_layout_config dt_chordis_layouts[] = {
    DT_INST_FOREACH_STATUS_OKAY(_LAY_ENTRY)
};

#endif /* DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_layout) */

/* ── Initialization ───────────────────────────────────────────────────── */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set) ||                                        \
    DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_layout)

static int nicola_char_combo_init(void) {
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_combo_set)
    chordis_set_static_char_combos(
        CDIS_DT_CHAR_COMBO_COUNT > 0u ? &dt_char_combos[1] : NULL,
        CDIS_DT_CHAR_COMBO_COUNT,
        _cdis_cb_idx_count > 0 ? &dt_combo_bindings[1] : NULL,
        (size_t)_cdis_cb_idx_count,
        CDIS_DT_COMBO_BM_WORDS > 0u ? dt_effective_combo_bm : NULL,
        CDIS_DT_COMBO_BM_WORDS > 0u ? dt_chain_stage1_combo_bm : NULL,
        CDIS_DT_COMBO_BM_WORDS > 0u ? dt_direct_triple_combo_bm : NULL,
        CDIS_DT_COMBO_BM_WORDS);
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_layout)
    chordis_set_static_layouts(dt_chordis_layouts, ARRAY_SIZE(dt_chordis_layouts));
#endif
    return 0;
}

SYS_INIT(nicola_char_combo_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif /* combo_set || layout */
