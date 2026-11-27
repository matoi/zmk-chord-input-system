/* Host adapter-test stub for <zmk/events/keycode_state_changed.h> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <zmk/event_manager.h>
#include <zmk/hid.h>

struct zmk_keycode_state_changed {
    uint8_t  usage_page;
    uint32_t keycode;
    uint8_t  implicit_modifiers;
    bool     state;
    int64_t  timestamp;
};

static inline struct zmk_keycode_state_changed *
as_zmk_keycode_state_changed(const zmk_event_t *eh) {
    if (eh == NULL || eh->kind != MOCK_ZMK_EVENT_KEYCODE) {
        return NULL;
    }
    return (struct zmk_keycode_state_changed *)eh->data;
}
