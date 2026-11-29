/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Public passthrough-state coordination for chord-input-aware behaviors.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <zmk/behavior.h>

/*
 * Behaviors owned by this module acquire/release the shared passthrough state
 * on an actual inactive->active / active->inactive transition. External
 * behaviors can instead opt into the devicetree passthrough-behaviors provider
 * ABI documented by zmk,cdis-config.yaml.
 */
void chordis_passthrough_state_acquire(void);
void chordis_passthrough_state_release(void);
bool chordis_is_passthrough_behavior_active(void);

/*
 * Compact shared storage for active default-layer passthrough bindings.
 * Keeps only currently held passthrough keys in RAM (sized by
 * CONFIG_ZMK_CHORDIS_MAX_TRACKERS) instead of duplicating ZMK_KEYMAP_LEN-sized
 * struct zmk_behavior_binding arrays in each behavior adapter.
 */
enum chordis_pt_binding_owner {
    CHORDIS_PT_OWNER_CHAR = 1,
    CHORDIS_PT_OWNER_THUMB = 2,
    CHORDIS_PT_OWNER_PASSTHROUGH = 3,
};

bool chordis_pt_binding_store(enum chordis_pt_binding_owner owner,
                              uint32_t position,
                              const struct zmk_behavior_binding *binding,
                              uint8_t layer);
bool chordis_pt_binding_take(enum chordis_pt_binding_owner owner,
                             uint32_t position,
                             struct zmk_behavior_binding *out,
                             uint8_t *layer_out);
#ifdef CHORDIS_HOST_TEST
void chordis_pt_binding_clear_all(void);
#endif

/*
 * Passthrough-word coordination hooks.
 * Allows toggle/auto-off/host-sync to detect &cdis_pt_word specifically and
 * silently clear it (without emitting LANG1) on mode OFF or endpoint switches.
 */
typedef void (*chordis_pt_word_silent_deactivate_fn_t)(void);
void chordis_pt_word_register_silent_deactivate(
    chordis_pt_word_silent_deactivate_fn_t fn);
void chordis_pt_word_state_acquire(void);
void chordis_pt_word_state_release(void);
bool chordis_is_pt_word_active(void);
void chordis_pt_word_deactivate_silent(void);

/*
 * Common predicate for every chord-input behavior that can fall through to
 * the base layer. This deliberately includes engine-owned holds even when
 * their hold binding is not a HID modifier.
 */
bool chordis_should_passthrough(void);
