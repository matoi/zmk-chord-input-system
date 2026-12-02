/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Unified input source & per-endpoint profile registry shared between
 * &cdis_src, &cdis_layer, chordis_engine, &cdis_pt_word, and optional
 * host input source synchronization.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zmk-chordis/endpoints.h>

#define CHORDIS_MAX_INPUT_SOURCES 16
#define CHORDIS_MAX_PROFILES      8
#define CHORDIS_SOURCE_UNMAPPED   0xFF
#define CHORDIS_PROFILE_NONE      0xFF
#define CHORDIS_PROFILE_LABEL_MAX 24

struct chordis_input_source {
    uint8_t source_id; /* 0..=254 (CHORDIS_SOURCE_UNMAPPED is reserved) */
    uint8_t layer;     /* 0 = default layer, >0 = non-default ZMK layer */
    uint32_t keycode;  /* ZMK encoded keycode tapped on local switch, 0 = none */
};

struct chordis_input_profile_view {
    const struct chordis_input_source *sources;
    const char *label;      /* Optional UTF-8 display label (<= 24 bytes), "" when unset */
    uint32_t endpoint_mask; /* bit 0 = USB, bit 1..16 = BLE#0..15; 0 when is_default */
    uint8_t profile_id;     /* 0..=254 (CHORDIS_PROFILE_NONE is reserved) */
    uint8_t source_count;
    bool is_default;
    bool suppress_layer_default;
};

#ifdef CHORDIS_HOST_TEST
struct chordis_input_profile {
    uint32_t endpoint_mask;
    uint8_t profile_id;
    const char *label;
    bool is_default;
    bool suppress_layer_default;
    struct chordis_input_source sources[CHORDIS_MAX_INPUT_SOURCES];
    size_t source_count;
};
#endif

/**
 * Convert an endpoint ID (CDIS_EP_USB / CDIS_EP_BLE(0..15)) to a dense slot
 * index (0 = USB, 1..16 = BLE#0..15), or -1 if invalid.
 */
int chordis_endpoint_id_to_slot(uint8_t ep_id);

/**
 * Convert a dense slot index (0 = USB, 1..16 = BLE#0..15) back to an endpoint
 * ID (CDIS_EP_USB / CDIS_EP_BLE(n)), or CDIS_EP_UNKNOWN if out of range.
 */
uint8_t chordis_endpoint_slot_to_id(int slot_idx);

#ifdef CHORDIS_HOST_TEST
/**
 * Replace the active input source registry with a single default (fallback)
 * profile (up to CHORDIS_MAX_INPUT_SOURCES entries). Resets per-slot
 * suppress_layer state to false.
 */
void chordis_sources_set(const struct chordis_input_source *entries, size_t count);

/**
 * Replace the profile table with up to CHORDIS_MAX_PROFILES endpoint profiles.
 * Resets per-slot suppress_layer states to each slot's profile default.
 */
void chordis_profiles_set(const struct chordis_input_profile *profiles, size_t count);

/**
 * Clear all registered profiles/sources and reset active endpoint and slot
 * states (primarily for host unit tests).
 */
void chordis_sources_clear(void);
#endif

/**
 * Set/get the active endpoint slot index (0 = USB, 1..16 = BLE#0..15, -1 = unknown).
 */
void chordis_sources_set_active_endpoint_slot(int slot_idx);
int chordis_sources_get_active_endpoint_slot(void);

/**
 * Enumerate registered input source profiles (0..chordis_profile_count()-1).
 */
size_t chordis_profile_count(void);
const struct chordis_input_profile_view *chordis_profile_at(size_t index);
int chordis_profile_index_by_id(uint8_t profile_id);
bool chordis_profile_has_any_layer(const struct chordis_input_profile_view *profile);

/**
 * Resolve the DT default profile (ignoring runtime override) or the effective
 * profile (respecting per-slot runtime override) for a slot / active slot.
 */
const struct chordis_input_profile_view *chordis_default_profile_for_slot(int slot_idx);
const struct chordis_input_profile_view *chordis_profile_for_slot(int slot_idx);
const struct chordis_input_profile_view *chordis_active_profile(void);

/**
 * Per-slot runtime profile selection (USB and BLE#0..15).
 */
int chordis_slot_get_profile_index(int slot_idx);
uint8_t chordis_slot_get_profile_id(int slot_idx);
bool chordis_slot_is_profile_overridden(int slot_idx);
bool chordis_slot_set_profile_by_id(int slot_idx, uint8_t profile_id);
bool chordis_slot_step_profile(int slot_idx, int delta);
void chordis_slot_reset_profile(int slot_idx);

/**
 * Return the DTS default suppress_layer value for the given slot (or active slot).
 */
bool chordis_profile_suppress_layer_default_for_slot(int slot_idx);

/**
 * Per-slot RAM suppress_layer state (shared between &cdis_layer and host_sync).
 */
bool chordis_slot_get_suppress_layer(int slot_idx);
void chordis_slot_set_suppress_layer(int slot_idx, bool suppress);
void chordis_slot_reset_suppress_layer(int slot_idx);

/**
 * Return true if layer activation is effectively suppressed for the active slot
 * (either its profile has no non-default layers, or its slot suppress_layer is true).
 */
bool chordis_active_is_layer_suppressed(void);

/**
 * Look up a registered input source by numeric ID in the specified slot's
 * profile (or the active slot's profile), or NULL if not registered.
 */
const struct chordis_input_source *chordis_source_find_for_slot(int slot_idx, uint8_t source_id);
const struct chordis_input_source *chordis_source_find(uint8_t source_id);

/**
 * Return the target ZMK layer index (0 = default layer, >0 = non-default layer)
 * registered for `source_id`, or -1 if `source_id` is unmapped.
 */
int chordis_source_layer_for_slot(int slot_idx, uint8_t source_id);
int chordis_source_layer_for_id(uint8_t source_id);

/**
 * Return the ZMK encoded keycode registered for `source_id` in the active
 * profile, or 0 if unmapped/unset.
 */
uint32_t chordis_source_keycode_for_id(uint8_t source_id);

/**
 * Return true if at least one registered input source in the specified (or active)
 * profile maps to a non-default layer (> 0).
 */
bool chordis_sources_has_any_layer_for_slot(int slot_idx);
bool chordis_sources_has_any_layer(void);

/**
 * Return the first source_id mapped to `layer` (> 0) in the active profile,
 * or 1 as fallback if none matches.
 */
uint8_t chordis_source_id_for_layer(int layer);

/**
 * Track the currently active logical input source ID in core so &cdis_src,
 * &cdis_layer, &cdis_pt_word, auto-off, and optional host_sync stay consistent
 * even without CONFIG_ZMK_CHORDIS_HOST_SYNC.
 */
void chordis_set_current_source_id(uint8_t source_id);
uint8_t chordis_get_current_source_id(void);
