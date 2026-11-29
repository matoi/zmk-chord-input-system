/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified input source registry populated from `zmk,chord-input-source` DT nodes
 * (or programmatically in host unit tests).
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <zmk-chordis/sources.h>

#if !defined(CHORDIS_HOST_TEST) || defined(CHORDIS_ADAPTER_HOST_TEST)
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zmk/keymap.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static struct chordis_input_source registered_sources[CHORDIS_MAX_INPUT_SOURCES];
static size_t registered_source_count;
static atomic_t current_source_id;

void chordis_sources_set(const struct chordis_input_source *entries, size_t count) {
    registered_source_count = 0;
    if (entries == NULL) {
        return;
    }

    for (size_t i = 0; i < count && registered_source_count < CHORDIS_MAX_INPUT_SOURCES; i++) {
        uint8_t sid = entries[i].source_id;
        if (sid == CHORDIS_SOURCE_UNMAPPED) {
            LOG_ERR("chordis source: ignoring reserved source_id 0xFF");
            continue;
        }
        bool dup = false;
        for (size_t j = 0; j < registered_source_count; j++) {
            if (registered_sources[j].source_id == sid) {
                dup = true;
                break;
            }
        }
        if (dup) {
            LOG_ERR("chordis source: ignoring duplicate source_id %u", sid);
            continue;
        }
        registered_sources[registered_source_count++] = entries[i];
    }
}

void chordis_sources_clear(void) {
    registered_source_count = 0;
    atomic_set(&current_source_id, 0);
}

const struct chordis_input_source *chordis_source_find(uint8_t source_id) {
    if (source_id == CHORDIS_SOURCE_UNMAPPED) {
        return NULL;
    }
    for (size_t i = 0; i < registered_source_count; i++) {
        if (registered_sources[i].source_id == source_id) {
            return &registered_sources[i];
        }
    }
    return NULL;
}

int chordis_source_layer_for_id(uint8_t source_id) {
    const struct chordis_input_source *src = chordis_source_find(source_id);
    if (src == NULL) {
        return -1;
    }
    return (int)src->layer;
}

uint32_t chordis_source_keycode_for_id(uint8_t source_id) {
    const struct chordis_input_source *src = chordis_source_find(source_id);
    if (src == NULL) {
        return 0;
    }
    return src->keycode;
}

bool chordis_sources_has_any_layer(void) {
    for (size_t i = 0; i < registered_source_count; i++) {
        if (registered_sources[i].layer > 0) {
            return true;
        }
    }
    return false;
}

uint8_t chordis_source_id_for_layer(int layer) {
    if (layer <= 0) {
        return 0;
    }
    for (size_t i = 0; i < registered_source_count; i++) {
        if ((int)registered_sources[i].layer == layer) {
            return registered_sources[i].source_id;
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

#define DT_DRV_COMPAT zmk_chord_input_source

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= CHORDIS_MAX_INPUT_SOURCES,
             "too many okay zmk,chord-input-source nodes (max 16)");

#ifdef ZMK_KEYMAP_LAYERS_LEN
#define CDIS_SRC_ASSERT_LAYER(n)                                                                   \
    BUILD_ASSERT(DT_INST_PROP_OR(n, layer, 0) >= 0 &&                                              \
                     DT_INST_PROP_OR(n, layer, 0) < ZMK_KEYMAP_LAYERS_LEN,                         \
                 "zmk,chord-input-source layer is out of range");
#else
#define CDIS_SRC_ASSERT_LAYER(n)                                                                   \
    BUILD_ASSERT(DT_INST_PROP_OR(n, layer, 0) >= 0 && DT_INST_PROP_OR(n, layer, 0) <= 255,         \
                 "zmk,chord-input-source layer is out of range");
#endif

#define CDIS_SRC_CAT2_(a, b) a##b
#define CDIS_SRC_CAT2(a, b)  CDIS_SRC_CAT2_(a, b)

#define CDIS_SRC_ASSERT_INST(n)                                                                    \
    BUILD_ASSERT(DT_INST_PROP(n, source_id) >= 0 &&                                                \
                     DT_INST_PROP(n, source_id) < CHORDIS_SOURCE_UNMAPPED,                         \
                 "zmk,chord-input-source source-id must be in 0..254");                            \
    CDIS_SRC_ASSERT_LAYER(n)                                                                       \
    enum { CDIS_SRC_CAT2(_cdis_src_unique_id_, DT_INST_PROP(n, source_id)) = 0 };

DT_INST_FOREACH_STATUS_OKAY(CDIS_SRC_ASSERT_INST)

#define CDIS_SRC_DT_ENTRY(n)                                                                       \
    {                                                                                              \
        .source_id = (uint8_t)DT_INST_PROP(n, source_id),                                          \
        .layer = (uint8_t)DT_INST_PROP_OR(n, layer, 0),                                            \
        .keycode = (uint32_t)DT_INST_PROP(n, keycode),                                             \
    },

static const struct chordis_input_source dt_chordis_sources[] = {
    DT_INST_FOREACH_STATUS_OKAY(CDIS_SRC_DT_ENTRY)
};

static int chordis_sources_dt_init(void) {
    chordis_sources_set(dt_chordis_sources, ARRAY_SIZE(dt_chordis_sources));
    return 0;
}

/* Run before host_sync (CONFIG_APPLICATION_INIT_PRIORITY) so DT sources are ready. */
SYS_INIT(chordis_sources_dt_init, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */

#endif /* !CHORDIS_HOST_TEST || CHORDIS_ADAPTER_HOST_TEST */
