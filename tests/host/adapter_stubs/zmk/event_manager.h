/* Host adapter-test stub for <zmk/event_manager.h> */
#pragma once

#define ZMK_EV_EVENT_BUBBLE 0

enum mock_zmk_event_kind {
    MOCK_ZMK_EVENT_KEYCODE = 1,
    MOCK_ZMK_EVENT_POSITION = 2,
};

typedef struct mock_zmk_event {
    enum mock_zmk_event_kind kind;
    void *data;
} zmk_event_t;

typedef int (*zmk_listener_cb_t)(const zmk_event_t *eh);

void mock_register_zmk_keycode_state_changed_listener(zmk_listener_cb_t cb);
void mock_register_zmk_position_state_changed_listener(zmk_listener_cb_t cb);

#define ZMK_LISTENER(name, cb) \
    static const zmk_listener_cb_t __zmk_listener_##name = (cb)

#define ZMK_SUBSCRIPTION(name, ev_type)                                        \
    static void __attribute__((constructor))                                   \
    __zmk_sub_##name##_##ev_type(void) {                                       \
        mock_register_##ev_type##_listener(__zmk_listener_##name);             \
    }
