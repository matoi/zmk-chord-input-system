/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * ZMK event raised whenever the keyboard's active IME synchronization state
 * (ime_on or layer_suppressed) changes. Allows LED widgets, OLED displays,
 * and other ZMK modules to observe host OS IME state even on normal layouts.
 */

#pragma once

#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zmk/event_manager.h>

struct zmk_chordis_ime_state_changed {
    bool ime_on;
    bool layer_suppressed;
};

ZMK_EVENT_DECLARE(zmk_chordis_ime_state_changed);
