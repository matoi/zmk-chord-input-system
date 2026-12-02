/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified input source & per-endpoint profile registry populated directly from
 * `zmk,chord-input-profile` and `zmk,chord-input-source` DT nodes in Flash
 * (RODATA), keeping runtime RAM overhead to a single table pointer + per-slot
 * suppress_layer flags.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zmk/keymap.h>
#endif

#ifndef CHORDIS_HOST_TEST
#if !IS_ENABLED(CONFIG_ZMK_CHORDIS_HOST_SYNC)
#if IS_ENABLED(CONFIG_ZMK_BLE)
#include <zmk/ble.h>
#endif
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/endpoint_changed.h>
#endif
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static const struct chordis_input_profile_view *active_profile_table;
static size_t active_profile_count;
static int active_endpoint_slot = CDIS_EP_SLOT_USB;
static bool slot_suppress_layer[CDIS_EP_SLOT_COUNT];
static int8_t slot_profile_override[CDIS_EP_SLOT_COUNT];
static atomic_t current_source_id;

int chordis_endpoint_id_to_slot(uint8_t ep_id) {
    if (ep_id == CDIS_EP_USB) {
        return CDIS_EP_SLOT_USB;
    }
    if (ep_id >= CDIS_EP_BLE_BASE && ep_id <= CDIS_EP_BLE_MAX) {
        return CDIS_EP_SLOT_BLE((int)(ep_id - CDIS_EP_BLE_BASE));
    }
    return -1;
}

uint8_t chordis_endpoint_slot_to_id(int slot_idx) {
    if (slot_idx == CDIS_EP_SLOT_USB) {
        return CDIS_EP_USB;
    }
    if (slot_idx > CDIS_EP_SLOT_USB && slot_idx < CDIS_EP_SLOT_COUNT) {
        return (uint8_t)CDIS_EP_BLE(slot_idx - 1);
    }
    return CDIS_EP_UNKNOWN;
}

static void init_all_slot_defaults(void) {
    for (int i = 0; i < CDIS_EP_SLOT_COUNT; i++) {
        slot_profile_override[i] = -1;
        slot_suppress_layer[i] = chordis_profile_suppress_layer_default_for_slot(i);
    }
}

#ifdef CHORDIS_HOST_TEST
static struct chordis_input_source test_source_pool[CHORDIS_MAX_PROFILES][CHORDIS_MAX_INPUT_SOURCES];
static struct chordis_input_profile_view test_profile_views[CHORDIS_MAX_PROFILES];

static size_t sanitize_sources(struct chordis_input_source *dst,
                               const struct chordis_input_source *src,
                               size_t count) {
    size_t out_count = 0;
    if (src == NULL) {
        return 0;
    }
    for (size_t i = 0; i < count && out_count < CHORDIS_MAX_INPUT_SOURCES; i++) {
        uint8_t sid = src[i].source_id;
        if (sid == CHORDIS_SOURCE_UNMAPPED) {
            LOG_ERR("chordis source: ignoring reserved source_id 0xFF");
            continue;
        }
        bool dup = false;
        for (size_t j = 0; j < out_count; j++) {
            if (dst[j].source_id == sid) {
                dup = true;
                break;
            }
        }
        if (dup) {
            LOG_ERR("chordis source: ignoring duplicate source_id %u", sid);
            continue;
        }
        dst[out_count++] = src[i];
    }
    return out_count;
}

void chordis_sources_set(const struct chordis_input_source *entries, size_t count) {
    active_profile_table = NULL;
    active_profile_count = 0;
    memset(test_profile_views, 0, sizeof(test_profile_views));

    if (entries != NULL && count > 0) {
        size_t n = sanitize_sources(test_source_pool[0], entries, count);
        if (n > 0) {
            test_profile_views[0].sources = test_source_pool[0];
            test_profile_views[0].label = "";
            test_profile_views[0].endpoint_mask = 0;
            test_profile_views[0].profile_id = 0;
            test_profile_views[0].source_count = (uint8_t)n;
            test_profile_views[0].is_default = true;
            test_profile_views[0].suppress_layer_default = false;
            active_profile_table = test_profile_views;
            active_profile_count = 1;
        }
    }
    init_all_slot_defaults();
}

void chordis_profiles_set(const struct chordis_input_profile *profiles, size_t count) {
    active_profile_table = NULL;
    active_profile_count = 0;
    memset(test_profile_views, 0, sizeof(test_profile_views));

    if (profiles != NULL) {
        uint32_t seen_ep_mask = 0;
        bool seen_default = false;

        for (size_t i = 0; i < count && active_profile_count < CHORDIS_MAX_PROFILES; i++) {
            const struct chordis_input_profile *in = &profiles[i];
            if (in->profile_id == CHORDIS_PROFILE_NONE) {
                LOG_ERR("chordis profile: ignoring reserved profile_id 0xFF");
                continue;
            }
            uint32_t valid_mask = 0;
            if (in->is_default) {
                if (seen_default) {
                    LOG_ERR("chordis profile: ignoring duplicate default profile");
                    continue;
                }
                seen_default = true;
            } else {
                valid_mask = in->endpoint_mask & ((1u << CDIS_EP_SLOT_COUNT) - 1u);
                if (valid_mask == 0) {
                    LOG_ERR("chordis profile: ignoring profile with empty/invalid endpoints");
                    continue;
                }
                if ((valid_mask & seen_ep_mask) != 0) {
                    LOG_ERR("chordis profile: stripping overlapping endpoints 0x%05x",
                            valid_mask & seen_ep_mask);
                    valid_mask &= ~seen_ep_mask;
                    if (valid_mask == 0) {
                        continue;
                    }
                }
                seen_ep_mask |= valid_mask;
            }

            uint8_t pid = in->profile_id;
            for (size_t j = 0; j < active_profile_count; j++) {
                if (test_profile_views[j].profile_id == pid) {
                    /* Auto-assign next free ID when test fixture omitted profile_id (0). */
                    uint8_t candidate = 0;
                    while (candidate < CHORDIS_PROFILE_NONE) {
                        bool used = false;
                        for (size_t k = 0; k < active_profile_count; k++) {
                            if (test_profile_views[k].profile_id == candidate) {
                                used = true;
                                break;
                            }
                        }
                        if (!used) {
                            break;
                        }
                        candidate++;
                    }
                    pid = candidate;
                    break;
                }
            }

            size_t idx = active_profile_count++;
            size_t n = sanitize_sources(test_source_pool[idx], in->sources, in->source_count);
            test_profile_views[idx].sources = test_source_pool[idx];
            test_profile_views[idx].label = (in->label != NULL) ? in->label : "";
            test_profile_views[idx].endpoint_mask = in->is_default ? 0u : valid_mask;
            test_profile_views[idx].profile_id = pid;
            test_profile_views[idx].source_count = (uint8_t)n;
            test_profile_views[idx].is_default = in->is_default;
            test_profile_views[idx].suppress_layer_default = in->suppress_layer_default;
        }
        if (active_profile_count > 0) {
            active_profile_table = test_profile_views;
        }
    }
    init_all_slot_defaults();
}

void chordis_sources_clear(void) {
    active_profile_table = NULL;
    active_profile_count = 0;
    active_endpoint_slot = CDIS_EP_SLOT_USB;
    memset(slot_suppress_layer, 0, sizeof(slot_suppress_layer));
    memset(slot_profile_override, -1, sizeof(slot_profile_override));
    atomic_set(&current_source_id, 0);
}
#endif /* CHORDIS_HOST_TEST */

void chordis_sources_set_active_endpoint_slot(int slot_idx) {
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        active_endpoint_slot = slot_idx;
    } else {
        active_endpoint_slot = -1;
    }
}

int chordis_sources_get_active_endpoint_slot(void) {
    return active_endpoint_slot;
}

size_t chordis_profile_count(void) {
    return (active_profile_table != NULL) ? active_profile_count : 0u;
}

const struct chordis_input_profile_view *chordis_profile_at(size_t index) {
    if (active_profile_table == NULL || index >= active_profile_count) {
        return NULL;
    }
    return &active_profile_table[index];
}

int chordis_profile_index_by_id(uint8_t profile_id) {
    if (active_profile_table == NULL || profile_id == CHORDIS_PROFILE_NONE) {
        return -1;
    }
    for (size_t i = 0; i < active_profile_count; i++) {
        if (active_profile_table[i].profile_id == profile_id) {
            return (int)i;
        }
    }
    return -1;
}

bool chordis_profile_has_any_layer(const struct chordis_input_profile_view *profile) {
    if (profile == NULL || profile->sources == NULL) {
        return false;
    }
    for (size_t i = 0; i < profile->source_count; i++) {
        if (profile->sources[i].layer > 0) {
            return true;
        }
    }
    return false;
}

static int default_profile_index_for_slot(int slot_idx) {
    if (active_profile_table == NULL || active_profile_count == 0u) {
        return -1;
    }
    int fallback_idx = -1;
    uint32_t slot_bit =
        (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) ? (1u << (unsigned)slot_idx) : 0u;

    for (size_t i = 0; i < active_profile_count; i++) {
        const struct chordis_input_profile_view *p = &active_profile_table[i];
        if (!p->is_default && slot_bit != 0u && (p->endpoint_mask & slot_bit) != 0u) {
            return (int)i;
        }
        if (p->is_default && fallback_idx < 0) {
            fallback_idx = (int)i;
        }
    }
    return fallback_idx;
}

const struct chordis_input_profile_view *chordis_default_profile_for_slot(int slot_idx) {
    int idx = default_profile_index_for_slot(slot_idx);
    return (idx >= 0) ? &active_profile_table[idx] : NULL;
}

int chordis_slot_get_profile_index(int slot_idx) {
    if (active_profile_table == NULL || active_profile_count == 0u) {
        return -1;
    }
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        int8_t ov = slot_profile_override[slot_idx];
        if (ov >= 0 && (size_t)ov < active_profile_count) {
            return (int)ov;
        }
    }
    return default_profile_index_for_slot(slot_idx);
}

uint8_t chordis_slot_get_profile_id(int slot_idx) {
    int idx = chordis_slot_get_profile_index(slot_idx);
    if (idx < 0) {
        return CHORDIS_PROFILE_NONE;
    }
    return active_profile_table[idx].profile_id;
}

bool chordis_slot_is_profile_overridden(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= CDIS_EP_SLOT_COUNT ||
        active_profile_table == NULL || active_profile_count == 0u) {
        return false;
    }
    int8_t ov = slot_profile_override[slot_idx];
    return ov >= 0 && (size_t)ov < active_profile_count;
}

bool chordis_slot_set_profile_by_id(int slot_idx, uint8_t profile_id) {
    if (slot_idx < 0 || slot_idx >= CDIS_EP_SLOT_COUNT) {
        return false;
    }
    if (profile_id == CHORDIS_PROFILE_NONE) {
        slot_profile_override[slot_idx] = -1;
        return true;
    }
    int idx = chordis_profile_index_by_id(profile_id);
    if (idx < 0) {
        return false;
    }
    int def_idx = default_profile_index_for_slot(slot_idx);
    slot_profile_override[slot_idx] = (idx == def_idx) ? -1 : (int8_t)idx;
    return true;
}

bool chordis_slot_step_profile(int slot_idx, int delta) {
    if (slot_idx < 0 || slot_idx >= CDIS_EP_SLOT_COUNT ||
        active_profile_table == NULL || active_profile_count == 0u) {
        return false;
    }
    if (active_profile_count == 1u) {
        int def_idx = default_profile_index_for_slot(slot_idx);
        slot_profile_override[slot_idx] = (def_idx == 0) ? -1 : 0;
        return true;
    }
    int cur = chordis_slot_get_profile_index(slot_idx);
    int n = (int)active_profile_count;
    int next;
    if (cur < 0) {
        next = (delta >= 0) ? 0 : (n - 1);
    } else if (delta >= 0) {
        next = (cur + 1) % n;
    } else {
        next = (cur + n - 1) % n;
    }
    int def_idx = default_profile_index_for_slot(slot_idx);
    slot_profile_override[slot_idx] = (next == def_idx) ? -1 : (int8_t)next;
    return true;
}

void chordis_slot_reset_profile(int slot_idx) {
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        slot_profile_override[slot_idx] = -1;
    }
}

const struct chordis_input_profile_view *chordis_profile_for_slot(int slot_idx) {
    int idx = chordis_slot_get_profile_index(slot_idx);
    return (idx >= 0) ? &active_profile_table[idx] : NULL;
}

const struct chordis_input_profile_view *chordis_active_profile(void) {
    return chordis_profile_for_slot(active_endpoint_slot);
}

bool chordis_profile_suppress_layer_default_for_slot(int slot_idx) {
    const struct chordis_input_profile_view *p = chordis_profile_for_slot(slot_idx);
    return p != NULL && p->suppress_layer_default;
}

bool chordis_slot_get_suppress_layer(int slot_idx) {
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        return slot_suppress_layer[slot_idx];
    }
    return chordis_profile_suppress_layer_default_for_slot(slot_idx);
}

void chordis_slot_set_suppress_layer(int slot_idx, bool suppress) {
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        slot_suppress_layer[slot_idx] = suppress;
    }
}

void chordis_slot_reset_suppress_layer(int slot_idx) {
    if (slot_idx >= 0 && slot_idx < CDIS_EP_SLOT_COUNT) {
        slot_suppress_layer[slot_idx] = chordis_profile_suppress_layer_default_for_slot(slot_idx);
    }
}

bool chordis_active_is_layer_suppressed(void) {
    if (!chordis_sources_has_any_layer()) {
        return true;
    }
    return chordis_slot_get_suppress_layer(active_endpoint_slot);
}

const struct chordis_input_source *chordis_source_find_for_slot(int slot_idx, uint8_t source_id) {
    if (source_id == CHORDIS_SOURCE_UNMAPPED) {
        return NULL;
    }
    const struct chordis_input_profile_view *p = chordis_profile_for_slot(slot_idx);
    if (p == NULL || p->sources == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < p->source_count; i++) {
        if (p->sources[i].source_id == source_id) {
            return &p->sources[i];
        }
    }
    return NULL;
}

const struct chordis_input_source *chordis_source_find(uint8_t source_id) {
    return chordis_source_find_for_slot(active_endpoint_slot, source_id);
}

int chordis_source_layer_for_slot(int slot_idx, uint8_t source_id) {
    const struct chordis_input_source *src = chordis_source_find_for_slot(slot_idx, source_id);
    if (src == NULL) {
        return -1;
    }
    return (int)src->layer;
}

int chordis_source_layer_for_id(uint8_t source_id) {
    return chordis_source_layer_for_slot(active_endpoint_slot, source_id);
}

uint32_t chordis_source_keycode_for_id(uint8_t source_id) {
    const struct chordis_input_source *src = chordis_source_find(source_id);
    if (src == NULL) {
        return 0;
    }
    return src->keycode;
}

bool chordis_sources_has_any_layer_for_slot(int slot_idx) {
    const struct chordis_input_profile_view *p = chordis_profile_for_slot(slot_idx);
    if (p == NULL || p->sources == NULL) {
        return false;
    }
    for (size_t i = 0; i < p->source_count; i++) {
        if (p->sources[i].layer > 0) {
            return true;
        }
    }
    return false;
}

bool chordis_sources_has_any_layer(void) {
    return chordis_sources_has_any_layer_for_slot(active_endpoint_slot);
}

uint8_t chordis_source_id_for_layer(int layer) {
    if (layer <= 0) {
        return 0;
    }
    const struct chordis_input_profile_view *p = chordis_active_profile();
    if (p != NULL && p->sources != NULL) {
        for (size_t i = 0; i < p->source_count; i++) {
            if ((int)p->sources[i].layer == layer) {
                return p->sources[i].source_id;
            }
        }
    }
    return 1;
}

void chordis_set_current_source_id(uint8_t source_id) {
    atomic_set(&current_source_id, (atomic_val_t)source_id);
}

uint8_t chordis_get_current_source_id(void) {
    return (uint8_t)atomic_get(&current_source_id);
}

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)

#define CDIS_SRC_CAT2_(a, b)       a##b
#define CDIS_SRC_CAT2(a, b)        CDIS_SRC_CAT2_(a, b)
#define CDIS_SRC_CAT4_(a, b, c, d) a##b##c##d
#define CDIS_SRC_CAT4(a, b, c, d)  CDIS_SRC_CAT4_(a, b, c, d)

#ifdef ZMK_KEYMAP_LAYERS_LEN
/* Evaluate ZMK_KEYMAP_LAYERS_LEN once outside DT_FOREACH_CHILD_STATUS_OKAY so
 * nested child iteration in zmk,chord-input-profile does not blue-paint the
 * macro inside ZMK_KEYMAP_LAYERS_LEN itself. */
enum { CDIS_KEYMAP_LAYERS_LEN_CONST = (int)(ZMK_KEYMAP_LAYERS_LEN) };
#define CDIS_SRC_ASSERT_LAYER_NODE(node)                                                           \
    BUILD_ASSERT(DT_PROP_OR(node, layer, 0) >= 0 &&                                                \
                     DT_PROP_OR(node, layer, 0) < CDIS_KEYMAP_LAYERS_LEN_CONST,                    \
                 "zmk,chord-input-source layer is out of range");
#else
#define CDIS_SRC_ASSERT_LAYER_NODE(node)                                                           \
    BUILD_ASSERT(DT_PROP_OR(node, layer, 0) >= 0 && DT_PROP_OR(node, layer, 0) <= 255,             \
                 "zmk,chord-input-source layer is out of range");
#endif

#define CDIS_SRC_ASSERT_NODE(node, scope_tag)                                                      \
    BUILD_ASSERT(DT_PROP(node, source_id) >= 0 &&                                                  \
                     DT_PROP(node, source_id) < CHORDIS_SOURCE_UNMAPPED,                           \
                 "zmk,chord-input-source source-id must be in 0..254");                            \
    CDIS_SRC_ASSERT_LAYER_NODE(node)                                                               \
    enum { CDIS_SRC_CAT4(_cdis_src_uid_, scope_tag, _, DT_PROP(node, source_id)) = 0 };

#define CDIS_SRC_ENTRY_NODE(node)                                                                  \
    {                                                                                              \
        .source_id = (uint8_t)DT_PROP(node, source_id),                                            \
        .layer = (uint8_t)DT_PROP_OR(node, layer, 0),                                              \
        .keycode = (uint32_t)DT_PROP(node, keycode),                                               \
    },

/* ── Top-level zmk,chord-input-source nodes (not under a profile) ─────── */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_source)

#define CDIS_TOP_SRC_ASSERT_INST(n)                                                                \
    COND_CODE_1(DT_NODE_HAS_COMPAT(DT_PARENT(DT_INST(n, zmk_chord_input_source)),                  \
                                   zmk_chord_input_profile),                                       \
                (), (CDIS_SRC_ASSERT_NODE(DT_INST(n, zmk_chord_input_source), top)))

#define CDIS_TOP_SRC_ENTRY_INST(n)                                                                 \
    COND_CODE_1(DT_NODE_HAS_COMPAT(DT_PARENT(DT_INST(n, zmk_chord_input_source)),                  \
                                   zmk_chord_input_profile),                                       \
                (), (CDIS_SRC_ENTRY_NODE(DT_INST(n, zmk_chord_input_source))))

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT zmk_chord_input_source

DT_INST_FOREACH_STATUS_OKAY(CDIS_TOP_SRC_ASSERT_INST)

/* Leading sentinel keeps the array valid ISO C11 even when 0 top-level sources exist. */
static const struct chordis_input_source dt_top_chordis_sources[] = {
    { .source_id = CHORDIS_SOURCE_UNMAPPED, .layer = 0, .keycode = 0 },
    DT_INST_FOREACH_STATUS_OKAY(CDIS_TOP_SRC_ENTRY_INST)
};

#define CDIS_TOP_SRC_COUNT (ARRAY_SIZE(dt_top_chordis_sources) - 1u)

BUILD_ASSERT(CDIS_TOP_SRC_COUNT <= CHORDIS_MAX_INPUT_SOURCES,
             "too many top-level okay zmk,chord-input-source nodes (max 16)");

#else
#define CDIS_TOP_SRC_COUNT 0u
#endif /* DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_source) */

/* ── zmk,chord-input-profile nodes ────────────────────────────────────── */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile)

#undef DT_DRV_COMPAT
#define DT_DRV_COMPAT zmk_chord_input_profile

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zmk_chord_input_profile) <= CHORDIS_MAX_PROFILES,
             "too many okay zmk,chord-input-profile nodes (max 8)");

#define CDIS_EP_TO_BIT_CONST(ep)                                                                   \
    (((ep) == CDIS_EP_USB)                                                                         \
         ? (1u << CDIS_EP_SLOT_USB)                                                                \
         : (1u << (unsigned)CDIS_EP_SLOT_BLE((ep) - CDIS_EP_BLE_BASE)))

#define CDIS_PROF_ASSERT_EP_ELEM(node_id, prop, idx)                                               \
    BUILD_ASSERT(DT_PROP_BY_IDX(node_id, prop, idx) == CDIS_EP_USB ||                              \
                     (DT_PROP_BY_IDX(node_id, prop, idx) >= CDIS_EP_BLE_BASE &&                    \
                      DT_PROP_BY_IDX(node_id, prop, idx) <= CDIS_EP_BLE_MAX),                      \
                 "zmk,chord-input-profile endpoint must be CDIS_EP_USB or CDIS_EP_BLE(0..15)");    \
    enum { CDIS_SRC_CAT2(_cdis_prof_unique_ep_, DT_PROP_BY_IDX(node_id, prop, idx)) = 0 };

#define CDIS_PROF_EP_MASK_ELEM(node_id, prop, idx)                                                 \
    | CDIS_EP_TO_BIT_CONST(DT_PROP_BY_IDX(node_id, prop, idx))

#define CDIS_PROF_CHILD_ASSERT(child)                                                              \
    COND_CODE_1(DT_NODE_HAS_COMPAT(child, zmk_chord_input_source),                                 \
                (CDIS_SRC_ASSERT_NODE(child, DT_PARENT(child))), ())

#define CDIS_PROF_CHILD_ENTRY(child)                                                               \
    COND_CODE_1(DT_NODE_HAS_COMPAT(child, zmk_chord_input_source),                                 \
                (CDIS_SRC_ENTRY_NODE(child)), ())

#define CDIS_PROF_IS_DEFAULT_COUNT(n)                                                              \
    + COND_CODE_1(DT_INST_NODE_HAS_PROP(n, endpoints), (0u), (1u))

#define CDIS_PROF_ID_INST(n)    DT_INST_PROP_OR(n, profile_id, n)
#define CDIS_PROF_LABEL_INST(n) DT_INST_PROP_OR(n, label, "")

#define CDIS_PROF_DEFINE_INST(n)                                                                   \
    BUILD_ASSERT(CDIS_PROF_ID_INST(n) >= 0 && CDIS_PROF_ID_INST(n) < CHORDIS_PROFILE_NONE,         \
                 "zmk,chord-input-profile profile-id must be in 0..254");                          \
    enum { CDIS_SRC_CAT2(_cdis_prof_uid_, CDIS_PROF_ID_INST(n)) = 0 };                             \
    BUILD_ASSERT(sizeof(CDIS_PROF_LABEL_INST(n)) - 1u <= CHORDIS_PROFILE_LABEL_MAX,                \
                 "zmk,chord-input-profile label exceeds 24 bytes");                                \
    COND_CODE_1(DT_INST_NODE_HAS_PROP(n, endpoints),                                               \
                (BUILD_ASSERT(DT_INST_PROP_LEN(n, endpoints) > 0,                                  \
                              "zmk,chord-input-profile endpoints must not be empty");              \
                 DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), endpoints, CDIS_PROF_ASSERT_EP_ELEM)),       \
                ())                                                                                \
    DT_INST_FOREACH_CHILD_STATUS_OKAY(n, CDIS_PROF_CHILD_ASSERT)                                   \
    static const struct chordis_input_source CDIS_SRC_CAT2(dt_prof_sources_, n)[] = {              \
        { .source_id = CHORDIS_SOURCE_UNMAPPED, .layer = 0, .keycode = 0 },                        \
        DT_INST_FOREACH_CHILD_STATUS_OKAY(n, CDIS_PROF_CHILD_ENTRY)                                \
    };                                                                                             \
    BUILD_ASSERT(ARRAY_SIZE(CDIS_SRC_CAT2(dt_prof_sources_, n)) - 1u <= CHORDIS_MAX_INPUT_SOURCES, \
                 "too many zmk,chord-input-source children in profile (max 16)");

DT_INST_FOREACH_STATUS_OKAY(CDIS_PROF_DEFINE_INST)

#define CDIS_PROF_VIEW_INST(n)                                                                     \
    {                                                                                              \
        .sources = &CDIS_SRC_CAT2(dt_prof_sources_, n)[1],                                         \
        .label = CDIS_PROF_LABEL_INST(n),                                                          \
        .endpoint_mask = COND_CODE_1(                                                              \
            DT_INST_NODE_HAS_PROP(n, endpoints),                                                   \
            (0u DT_FOREACH_PROP_ELEM(DT_DRV_INST(n), endpoints, CDIS_PROF_EP_MASK_ELEM)), (0u)),   \
        .profile_id = (uint8_t)CDIS_PROF_ID_INST(n),                                               \
        .source_count = (uint8_t)(ARRAY_SIZE(CDIS_SRC_CAT2(dt_prof_sources_, n)) - 1u),            \
        .is_default = COND_CODE_1(DT_INST_NODE_HAS_PROP(n, endpoints), (false), (true)),           \
        .suppress_layer_default = DT_INST_PROP_OR(n, suppress_layer_default, false),               \
    },

#define CDIS_DT_DEFAULT_PROF_COUNT                                                                 \
    ((0u DT_INST_FOREACH_STATUS_OKAY(CDIS_PROF_IS_DEFAULT_COUNT)) +                                \
     (CDIS_TOP_SRC_COUNT > 0u ? 1u : 0u))

BUILD_ASSERT(CDIS_DT_DEFAULT_PROF_COUNT <= 1u,
             "at most one default profile (endpoints-omitted zmk,chord-input-profile or top-level "
             "zmk,chord-input-source nodes) is allowed");

#endif /* DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile) */

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile) ||                                          \
    DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_source)

/* Unified immutable profile table in Flash (RODATA): explicit DT profiles
 * followed by the optional top-level fallback entry (ignored when count == 0). */
static const struct chordis_input_profile_view dt_all_profiles[] = {
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile)
    DT_INST_FOREACH_STATUS_OKAY(CDIS_PROF_VIEW_INST)
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_source)
    {
        .sources = &dt_top_chordis_sources[1],
        .label = "",
        .endpoint_mask = 0u,
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile)
        .profile_id = (uint8_t)DT_NUM_INST_STATUS_OKAY(zmk_chord_input_profile),
#else
        .profile_id = 0u,
#endif
        .source_count = (uint8_t)CDIS_TOP_SRC_COUNT,
        .is_default = (CDIS_TOP_SRC_COUNT > 0u),
        .suppress_layer_default = false,
    },
#endif
};

BUILD_ASSERT(ARRAY_SIZE(dt_all_profiles) <= CHORDIS_MAX_PROFILES + 1u,
             "total zmk,chord-input-profile count exceeds CHORDIS_MAX_PROFILES (8)");

#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_profile)
BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zmk_chord_input_profile) +
                     (CDIS_TOP_SRC_COUNT > 0u ? 1u : 0u) <=
                 CHORDIS_MAX_PROFILES,
             "total zmk,chord-input-profile count exceeds CHORDIS_MAX_PROFILES (8)");
#endif

static int chordis_sources_dt_init(void) {
    active_profile_table = dt_all_profiles;
    active_profile_count = ARRAY_SIZE(dt_all_profiles);
#if DT_HAS_COMPAT_STATUS_OKAY(zmk_chord_input_source)
    /* Exclude trailing sentinel entry when all sources live inside profiles. */
    if (CDIS_TOP_SRC_COUNT == 0u && active_profile_count > 0u) {
        active_profile_count--;
    }
#endif
    init_all_slot_defaults();
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());
    chordis_state_seed();
    return 0;
}

/* Run before host_sync (CONFIG_APPLICATION_INIT_PRIORITY) so DT profiles are ready. */
SYS_INIT(chordis_sources_dt_init, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

#endif /* profile || source */

#endif /* !CHORDIS_HOST_TEST || CHORDIS_ADAPTER_HOST_TEST */

/* ── Standalone endpoint tracking when host_sync is disabled ──────────── */

#ifndef CHORDIS_HOST_TEST
#if !IS_ENABLED(CONFIG_ZMK_CHORDIS_HOST_SYNC)

static int standalone_selected_slot(void) {
    struct zmk_endpoint_instance ep = zmk_endpoints_selected();
#if IS_ENABLED(CONFIG_ZMK_BLE)
    if (ep.transport == ZMK_TRANSPORT_BLE) {
        int idx = zmk_ble_active_profile_index();
        return (idx >= 0 && idx < CDIS_EP_MAX_BLE_PROFILES) ? CDIS_EP_SLOT_BLE(idx) : -1;
    }
#endif
#if IS_ENABLED(CONFIG_ZMK_USB)
    if (ep.transport == ZMK_TRANSPORT_USB) {
        return CDIS_EP_SLOT_USB;
    }
#endif
    (void)ep;
    return -1;
}

static void standalone_endpoint_work_handler(struct k_work *work) {
    (void)work;
    int new_slot = standalone_selected_slot();
    chordis_sources_set_active_endpoint_slot(new_slot);
    chordis_clear_pending_off();
    chordis_pt_word_deactivate_silent();
    (void)chordis_engine_sync_switch_layer(0, k_uptime_get());
    chordis_set_current_source_id(0);
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());
    chordis_state_publish();
}
static K_WORK_DEFINE(standalone_endpoint_work, standalone_endpoint_work_handler);

static int standalone_endpoint_listener(const zmk_event_t *eh) {
    (void)eh;
    k_work_submit(&standalone_endpoint_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(cdis_sources_endpoint, standalone_endpoint_listener);
ZMK_SUBSCRIPTION(cdis_sources_endpoint, zmk_endpoint_changed);

static int standalone_endpoint_init(void) {
    chordis_sources_set_active_endpoint_slot(standalone_selected_slot());
    chordis_engine_set_sync_state(false, chordis_active_is_layer_suppressed());
    chordis_state_seed();
    return 0;
}

SYS_INIT(standalone_endpoint_init, APPLICATION, 99);

#endif /* !CONFIG_ZMK_CHORDIS_HOST_SYNC */
#endif /* !CHORDIS_HOST_TEST */
