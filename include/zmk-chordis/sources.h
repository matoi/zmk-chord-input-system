/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified input source registry shared between &cdis_src, chordis_engine,
 * &cdis_pt_word, and optional host input source synchronization.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CHORDIS_MAX_INPUT_SOURCES 16
#define CHORDIS_SOURCE_UNMAPPED   0xFF

struct chordis_input_source {
    uint8_t source_id; /* 0..=254 (CHORDIS_SOURCE_UNMAPPED is reserved) */
    uint8_t layer;     /* 0 = default layer, >0 = non-default ZMK layer */
    uint32_t keycode;  /* ZMK encoded keycode tapped on local switch, 0 = none */
};

/**
 * Replace the active input source registry entries (up to CHORDIS_MAX_INPUT_SOURCES).
 * Invalid entries (source_id == 0xFF or duplicate source_id) are ignored.
 */
void chordis_sources_set(const struct chordis_input_source *entries, size_t count);

/**
 * Clear all registered input sources (primarily for host unit tests).
 */
void chordis_sources_clear(void);

/**
 * Look up a registered input source by numeric ID, or NULL if not registered.
 */
const struct chordis_input_source *chordis_source_find(uint8_t source_id);

/**
 * Return the target ZMK layer index (0 = default layer, >0 = non-default layer)
 * registered for `source_id`, or -1 if `source_id` is unmapped.
 */
int chordis_source_layer_for_id(uint8_t source_id);

/**
 * Return the ZMK encoded keycode registered for `source_id`, or 0 if unmapped/unset.
 */
uint32_t chordis_source_keycode_for_id(uint8_t source_id);

/**
 * Return true if at least one registered input source maps to a non-default layer (> 0).
 */
bool chordis_sources_has_any_layer(void);

/**
 * Return the first source_id mapped to `layer` (> 0), or 1 as fallback if none matches.
 */
uint8_t chordis_source_id_for_layer(int layer);

/**
 * Track the currently active logical input source ID in core so &cdis_src,
 * &cdis_pt_word, auto-off, and optional host_sync stay consistent even without
 * CONFIG_ZMK_CHORDIS_HOST_SYNC.
 */
void chordis_set_current_source_id(uint8_t source_id);
uint8_t chordis_get_current_source_id(void);
