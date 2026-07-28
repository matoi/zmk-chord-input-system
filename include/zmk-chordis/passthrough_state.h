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
 * Common predicate for every chord-input behavior that can fall through to
 * the base layer. This deliberately includes engine-owned holds even when
 * their hold binding is not a HID modifier.
 */
bool chordis_should_passthrough(void);
