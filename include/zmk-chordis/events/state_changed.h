/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * ZMK event raised whenever the keyboard's Chordis runtime state changes on
 * the active endpoint (source_id, active_layer, layer_suppressed, helper_known,
 * pt_word, pending_off, or endpoint). Available from CONFIG_ZMK_CHORDIS_CORE
 * regardless of whether CONFIG_ZMK_CHORDIS_HOST_SYNC is enabled.
 */

#pragma once

#include <stdint.h>
#include <zephyr/kernel.h>
#include <zmk/event_manager.h>
#include <zmk-chordis/state.h>

struct zmk_chordis_state_changed {
    struct chordis_state state;
    uint16_t changed; /* CHORDIS_STATE_CHANGED_* bitmask */
};

ZMK_EVENT_DECLARE(zmk_chordis_state_changed);
