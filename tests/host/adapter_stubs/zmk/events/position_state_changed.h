/* Host adapter-test stub for <zmk/events/position_state_changed.h> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <zmk/event_manager.h>

struct zmk_position_state_changed {
    uint32_t position;
    bool     state;
    int64_t  timestamp;
};

static inline struct zmk_position_state_changed *
as_zmk_position_state_changed(const zmk_event_t *eh) {
    if (eh == NULL || eh->kind != MOCK_ZMK_EVENT_POSITION) {
        return NULL;
    }
    return (struct zmk_position_state_changed *)eh->data;
}
