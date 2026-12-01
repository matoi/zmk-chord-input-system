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

struct zmk_position_state_changed_event {
    zmk_event_t header;
    struct zmk_position_state_changed data;
};

static inline struct zmk_position_state_changed *
as_zmk_position_state_changed(const zmk_event_t *eh) {
    if (eh == NULL || eh->kind != MOCK_ZMK_EVENT_POSITION) {
        return NULL;
    }
    if (eh->data != NULL) {
        return (struct zmk_position_state_changed *)eh->data;
    }
    return &((struct zmk_position_state_changed_event *)eh)->data;
}

static inline struct zmk_position_state_changed_event
copy_raised_zmk_position_state_changed(const struct zmk_position_state_changed *ev) {
    struct zmk_position_state_changed_event copied = {
        .header = {
            .kind = MOCK_ZMK_EVENT_POSITION,
            .data = NULL,
        },
        .data = *ev,
    };
    return copied;
}
