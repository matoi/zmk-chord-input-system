/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Public passthrough-state coordination for chord-input-aware behaviors.
 */

#pragma once

#include <stdbool.h>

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
