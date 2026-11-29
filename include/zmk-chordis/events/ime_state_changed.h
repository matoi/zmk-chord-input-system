/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * ZMK event raised whenever the keyboard's active input source synchronization
 * state (source_id or layer_suppressed) changes. Allows LED widgets, OLED
 * displays, and other ZMK modules to observe host OS input sources even on
 * normal layouts.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zmk/event_manager.h>

struct zmk_chordis_ime_state_changed {
    uint8_t source_id;
    bool ime_on;
    bool layer_suppressed;
};

ZMK_EVENT_DECLARE(zmk_chordis_ime_state_changed);
