/* Host adapter-test stub for <zmk/event_manager.h> */
#pragma once

#define ZMK_EV_EVENT_BUBBLE   0
#define ZMK_EV_EVENT_HANDLED  1
#define ZMK_EV_EVENT_CAPTURED 2

enum mock_zmk_event_kind {
    MOCK_ZMK_EVENT_KEYCODE = 1,
    MOCK_ZMK_EVENT_POSITION = 2,
};

typedef struct mock_zmk_event {
    enum mock_zmk_event_kind kind;
    void *data;
} zmk_event_t;

typedef int (*zmk_listener_cb_t)(const zmk_event_t *eh);

struct zmk_listener {
    zmk_listener_cb_t callback;
};

void mock_register_zmk_keycode_state_changed_listener(const struct zmk_listener *l);
void mock_register_zmk_position_state_changed_listener(const struct zmk_listener *l);
int  mock_zmk_event_raise_at(zmk_event_t *eh, const struct zmk_listener *l);

#define ZMK_LISTENER(name, cb) \
    const struct zmk_listener zmk_listener_##name = { .callback = (cb) }

#define ZMK_SUBSCRIPTION(name, ev_type)                                        \
    static void __attribute__((constructor))                                   \
    __zmk_sub_##name##_##ev_type(void) {                                       \
        mock_register_##ev_type##_listener(&zmk_listener_##name);              \
    }

#define ZMK_EVENT_RAISE_AT(ev, mod)                                            \
    mock_zmk_event_raise_at(&(ev).header, &zmk_listener_##mod)
