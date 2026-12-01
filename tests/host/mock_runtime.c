/*
 * Mock runtime — implementations of stub Zephyr/ZMK symbols used by
 * chordis_engine.c when built for host tests.
 *
 * Captures HID emit and binding invocation calls into a global event log,
 * and tracks scheduled k_work_delayable timers in a fixed-size table that
 * tests can fire manually.
 */

#include "mock_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dt-bindings/zmk/keys.h>
#include <zephyr/kernel.h>
#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#ifdef CHORDIS_ADAPTER_HOST_TEST
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/position_state_changed.h>
#endif

extern struct k_mutex chordis_engine_mutex;

/* ── Globals ──────────────────────────────────────────────── */

struct mock_event       mock_event_log[MOCK_EVENT_LOG_SIZE];
int                     mock_event_count = 0;
int                     mock_verbose     = 0;
uint8_t                 mock_explicit_mods = 0;
int64_t                 mock_now_ms = 0;
int                     mock_binding_press_error = 0;
int                     mock_binding_release_error = 0;
int                     mock_layer_activate_error = 0;
int                     mock_layer_deactivate_error = 0;
uint32_t                mock_active_layers_mask = 1u; /* layer 0 default */
int                     mock_layer_activate_count = 0;
int                     mock_layer_deactivate_count = 0;
bool                    mock_dispatch_emitted_keycodes = false;
bool                    mock_e2e_behavior_effects = false;

struct mock_timer_slot  mock_timers[MOCK_MAX_TIMERS];

/* Mock keymap: per-layer/per-position bindings. Tests populate layer 0 via
 * mock_set_keymap_binding() or a specific layer via
 * mock_set_layer_keymap_binding(). Entries with NULL behavior_dev indicate
 * "no binding registered". */
static struct zmk_behavior_binding mock_keymap[MOCK_KEYMAP_LAYERS][MOCK_KEYMAP_SIZE];

/* ── Reset ────────────────────────────────────────────────── */

void mock_reset(void) {
    mock_event_count   = 0;
    mock_explicit_mods = 0;
    mock_now_ms        = 0;
    mock_binding_press_error = 0;
    mock_binding_release_error = 0;
    mock_layer_activate_error = 0;
    mock_layer_deactivate_error = 0;
    mock_active_layers_mask = 1u;
    mock_layer_activate_count = 0;
    mock_layer_deactivate_count = 0;
    mock_dispatch_emitted_keycodes = false;
    mock_e2e_behavior_effects = false;
#ifdef CHORDIS_ADAPTER_HOST_TEST
    mock_ext_pt_provider_state.active = false;
    mock_set_downstream_position_listener(NULL);
#endif
    memset(mock_event_log, 0, sizeof(mock_event_log));
    memset(mock_keymap,    0, sizeof(mock_keymap));
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        mock_timers[i].active = false;
        /* Keep .work pointer so re-scheduling the same delayable maps to the same slot */
    }
}

void mock_set_time(int64_t now_ms) {
    mock_now_ms = now_ms;
}

void mock_advance_time(int64_t now_ms) {
    for (;;) {
        int best = -1;
        for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
            if (!mock_timers[i].active) continue;
            if (mock_timers[i].due_at_ms > now_ms) continue;
            if (best < 0 || mock_timers[i].due_at_ms < mock_timers[best].due_at_ms) {
                best = i;
            }
        }
        if (best < 0) break;
        mock_fire_timer_slot(best);
    }
    mock_now_ms = now_ms;
}

void mock_set_layer_keymap_binding(uint8_t layer, uint8_t position,
                                   const char *behavior_dev, uint32_t param1) {
    if (layer >= MOCK_KEYMAP_LAYERS || position >= MOCK_KEYMAP_SIZE) return;
    mock_keymap[layer][position].behavior_dev = behavior_dev;
    mock_keymap[layer][position].param1       = param1;
    mock_keymap[layer][position].param2       = 0;
}

void mock_set_keymap_binding(uint8_t position, const char *behavior_dev,
                             uint32_t param1) {
    mock_set_layer_keymap_binding(0, position, behavior_dev, param1);
}

void mock_clear_keymap_bindings(void) {
    memset(mock_keymap, 0, sizeof(mock_keymap));
}

zmk_keymap_layer_id_t zmk_keymap_layer_default(void) { return 0; }

zmk_keymap_layer_id_t zmk_keymap_layer_index_to_id(zmk_keymap_layer_index_t layer_index) {
    if (layer_index >= MOCK_KEYMAP_LAYERS) {
        return ZMK_KEYMAP_LAYER_ID_INVAL;
    }
    return layer_index;
}

bool zmk_keymap_layer_active(zmk_keymap_layer_id_t layer) {
    if (layer == 0) {
        return true;
    }
    if (layer >= MOCK_KEYMAP_LAYERS) {
        return false;
    }
    return (mock_active_layers_mask & (1u << layer)) != 0;
}

zmk_keymap_layer_index_t zmk_keymap_highest_layer_active(void) {
    for (int i = MOCK_KEYMAP_LAYERS - 1; i >= 0; i--) {
        if (zmk_keymap_layer_active((zmk_keymap_layer_id_t)i)) {
            return (zmk_keymap_layer_index_t)i;
        }
    }
    return 0;
}

int zmk_keymap_layer_activate(zmk_keymap_layer_id_t layer) {
    if (mock_layer_activate_error < 0) {
        return mock_layer_activate_error;
    }
    if (layer < 32) {
        mock_active_layers_mask |= (1u << layer);
    }
    mock_layer_activate_count++;
    return 0;
}

int zmk_keymap_layer_deactivate(zmk_keymap_layer_id_t layer) {
    if (mock_layer_deactivate_error < 0) {
        return mock_layer_deactivate_error;
    }
    if (layer > 0 && layer < 32) {
        mock_active_layers_mask &= ~(1u << layer);
    }
    mock_layer_deactivate_count++;
    return 0;
}

const struct zmk_behavior_binding *
zmk_keymap_get_layer_binding_at_idx(zmk_keymap_layer_id_t layer, uint8_t binding_idx) {
    if (layer >= MOCK_KEYMAP_LAYERS || binding_idx >= MOCK_KEYMAP_SIZE) return NULL;
    if (mock_keymap[layer][binding_idx].behavior_dev == NULL) return NULL;
    return &mock_keymap[layer][binding_idx];
}

/* ── Event capture helpers ───────────────────────────────── */

static void capture_event(enum mock_event_kind k, uint32_t value, int64_t ts,
                          const char *behavior_dev, uint32_t layer) {
    if (mock_event_count >= MOCK_EVENT_LOG_SIZE) {
        fprintf(stderr, "mock_runtime: event log overflow\n");
        return;
    }
    mock_event_log[mock_event_count++] = (struct mock_event){
        .kind = k,
        .value = value,
        .timestamp = ts,
        .behavior_dev = behavior_dev,
        .layer = layer,
    };
}

const char *mock_event_kind_name(enum mock_event_kind k) {
    switch (k) {
    case MOCK_EVT_KEYCODE_PRESS:   return "KC_PRESS";
    case MOCK_EVT_KEYCODE_RELEASE: return "KC_RELEASE";
    case MOCK_EVT_BINDING_PRESS:   return "BIND_PRESS";
    case MOCK_EVT_BINDING_RELEASE: return "BIND_RELEASE";
    }
    return "?";
}

void mock_dump_log(void) {
    fprintf(stderr, "── mock event log (%d events) ──\n", mock_event_count);
    for (int i = 0; i < mock_event_count; i++) {
        fprintf(stderr, "  [%d] %-12s value=0x%08x ts=%lld\n",
                i,
                mock_event_kind_name(mock_event_log[i].kind),
                mock_event_log[i].value,
                (long long)mock_event_log[i].timestamp);
    }
}

/* ── Stub implementations ───────────────────────────────── */

uint8_t zmk_hid_get_explicit_mods(void) {
    return mock_explicit_mods;
}

int raise_zmk_keycode_state_changed_from_encoded(uint32_t encoded, bool pressed, int64_t timestamp) {
    if (chordis_engine_mutex.lock_count != 0) {
        fprintf(stderr,
                "mock_runtime: keycode emitted while chordis_engine_mutex is held (lock_count=%d)\n",
                chordis_engine_mutex.lock_count);
        abort();
    }
    capture_event(pressed ? MOCK_EVT_KEYCODE_PRESS : MOCK_EVT_KEYCODE_RELEASE,
                  encoded, timestamp, NULL, 0);
#ifdef CHORDIS_ADAPTER_HOST_TEST
    if (mock_dispatch_emitted_keycodes) {
        mock_dispatch_keycode_event((uint8_t)ZMK_HID_USAGE_PAGE(encoded),
                                    ZMK_HID_USAGE_ID(encoded),
                                    (uint8_t)SELECT_MODS(encoded),
                                    pressed, timestamp);
    }
#endif
    return 0;
}

static uint8_t mock_mod_bit_for_keycode(uint32_t encoded) {
    switch (encoded) {
    case LCTRL: return MOD_LCTL;
    case LSHFT: return MOD_LSFT;
    case LGUI:  return MOD_LGUI;
    case RCTRL: return MOD_RCTL;
    case RSHFT: return MOD_RSFT;
    default:    return 0;
    }
}

int zmk_behavior_invoke_binding(const struct zmk_behavior_binding *binding,
                                struct zmk_behavior_binding_event event,
                                bool pressed) {
    if (chordis_engine_mutex.lock_count != 0) {
        fprintf(stderr,
                "mock_runtime: behavior invoked while chordis_engine_mutex is held (lock_count=%d)\n",
                chordis_engine_mutex.lock_count);
        abort();
    }
    if (pressed && mock_binding_press_error < 0) {
        return mock_binding_press_error;
    }
    if (!pressed && mock_binding_release_error < 0) {
        return mock_binding_release_error;
    }
    capture_event(pressed ? MOCK_EVT_BINDING_PRESS : MOCK_EVT_BINDING_RELEASE,
                  binding ? binding->param1 : 0,
                  event.timestamp,
                  binding ? binding->behavior_dev : NULL,
                  event.layer);
    if (mock_e2e_behavior_effects && binding != NULL && binding->behavior_dev != NULL) {
        if (strcmp(binding->behavior_dev, "kp") == 0) {
            uint8_t mod_bit = mock_mod_bit_for_keycode(binding->param1);
            if (mod_bit != 0) {
                if (pressed) {
                    mock_explicit_mods |= mod_bit;
                } else {
                    mock_explicit_mods &= (uint8_t)~mod_bit;
                }
            }
#ifdef CHORDIS_ADAPTER_HOST_TEST
            if (mock_dispatch_emitted_keycodes) {
                mock_dispatch_keycode_event((uint8_t)ZMK_HID_USAGE_PAGE(binding->param1),
                                            ZMK_HID_USAGE_ID(binding->param1),
                                            (uint8_t)SELECT_MODS(binding->param1),
                                            pressed, event.timestamp);
            }
#endif
        } else if (strcmp(binding->behavior_dev, "mo") == 0) {
            if (pressed) {
                (void)zmk_keymap_layer_activate((zmk_keymap_layer_id_t)binding->param1);
            } else {
                (void)zmk_keymap_layer_deactivate((zmk_keymap_layer_id_t)binding->param1);
            }
        }
    }
    return 0;
}

/* ── Timer slot management ──────────────────────────────── */

static int find_or_alloc_slot(struct k_work_delayable *w) {
    /* Try to find existing slot for this work pointer */
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        if (mock_timers[i].work == w) return i;
    }
    /* Allocate a new slot */
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        if (mock_timers[i].work == NULL) {
            mock_timers[i].work = w;
            return i;
        }
    }
    fprintf(stderr, "mock_runtime: timer table full\n");
    return -1;
}

void k_work_init_delayable(struct k_work_delayable *w, k_work_handler_t h) {
    w->handler   = h;
    w->scheduled = false;
    w->delay_ms  = 0;
    /* Pre-register slot so timer table tracks it */
    find_or_alloc_slot(w);
}

int k_work_schedule(struct k_work_delayable *w, int delay) {
    int idx = find_or_alloc_slot(w);
    if (idx < 0) return -1;
    /* Match Zephyr: scheduling an already-pending delayable item is a no-op. */
    if (mock_timers[idx].active) {
        return 0;
    }
    mock_timers[idx].active   = true;
    mock_timers[idx].delay_ms = delay;
    mock_timers[idx].due_at_ms = mock_now_ms + delay;
    w->scheduled = true;
    w->delay_ms  = delay;
    return 0;
}

int k_work_reschedule(struct k_work_delayable *w, int delay) {
    int idx = find_or_alloc_slot(w);
    if (idx < 0) return -1;
    mock_timers[idx].active   = true;
    mock_timers[idx].delay_ms = delay;
    mock_timers[idx].due_at_ms = mock_now_ms + delay;
    w->scheduled = true;
    w->delay_ms  = delay;
    return 0;
}

int k_work_cancel_delayable(struct k_work_delayable *w) {
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        if (mock_timers[i].work == w) {
            mock_timers[i].active = false;
        }
    }
    w->scheduled = false;
    return 0;
}

int64_t k_uptime_get(void) { return mock_now_ms; }

/* ── Timer firing ────────────────────────────────────────── */

bool mock_fire_pending_timer(void) {
    /* Fire the active timer with the earliest absolute deadline.
     * If multiple are tied, fire the first one found. */
    int best = -1;
    for (int i = 0; i < MOCK_MAX_TIMERS; i++) {
        if (!mock_timers[i].active) continue;
        if (best < 0 || mock_timers[i].due_at_ms < mock_timers[best].due_at_ms) {
            best = i;
        }
    }
    if (best < 0) return false;
    return mock_fire_timer_slot(best);
}

bool mock_fire_timer_slot(int idx) {
    if (idx < 0 || idx >= MOCK_MAX_TIMERS) return false;
    if (!mock_timers[idx].active) return false;
    struct k_work_delayable *w = mock_timers[idx].work;
    mock_now_ms = mock_timers[idx].due_at_ms;
    mock_timers[idx].active = false;
    w->scheduled            = false;
    if (w->handler) {
        w->handler((struct k_work *)w);
    }
    return true;
}

#ifdef CHORDIS_ADAPTER_HOST_TEST

#define MOCK_MAX_DEVICES   32
#define MOCK_MAX_LISTENERS 16

static const struct device *mock_devices[MOCK_MAX_DEVICES];
static int mock_device_count = 0;

static const struct zmk_listener *mock_keycode_listeners[MOCK_MAX_LISTENERS];
static int mock_keycode_listener_count = 0;

static const struct zmk_listener *mock_position_listeners[MOCK_MAX_LISTENERS];
static int mock_position_listener_count = 0;
static zmk_listener_cb_t mock_downstream_position_listener = NULL;

struct mock_ext_pt_provider_data mock_ext_pt_provider_state = {
    .active = false,
};

const struct device mock_ext_pt_provider = {
    .name = "ext_pt_provider",
    .config = NULL,
    .data = &mock_ext_pt_provider_state,
    .api = NULL,
};

void mock_register_device(const struct device *dev) {
    if (dev == NULL || mock_device_count >= MOCK_MAX_DEVICES) {
        return;
    }
    mock_devices[mock_device_count++] = dev;
}

const struct device *zmk_behavior_get_binding(const char *name) {
    if (name == NULL) {
        return NULL;
    }
    for (int i = 0; i < mock_device_count; i++) {
        if (mock_devices[i] != NULL && mock_devices[i]->name != NULL &&
            strcmp(mock_devices[i]->name, name) == 0) {
            return mock_devices[i];
        }
    }
    return NULL;
}

void mock_register_zmk_keycode_state_changed_listener(const struct zmk_listener *l) {
    if (l == NULL || mock_keycode_listener_count >= MOCK_MAX_LISTENERS) {
        return;
    }
    mock_keycode_listeners[mock_keycode_listener_count++] = l;
}

void mock_register_zmk_position_state_changed_listener(const struct zmk_listener *l) {
    if (l == NULL || mock_position_listener_count >= MOCK_MAX_LISTENERS) {
        return;
    }
    mock_position_listeners[mock_position_listener_count++] = l;
}

void mock_set_downstream_position_listener(zmk_listener_cb_t cb) {
    mock_downstream_position_listener = cb;
}

static int dispatch_position_from(zmk_event_t *eh, int start_idx) {
    for (int i = start_idx; i < mock_position_listener_count; i++) {
        if (mock_position_listeners[i] != NULL &&
            mock_position_listeners[i]->callback != NULL) {
            int ret = mock_position_listeners[i]->callback(eh);
            if (ret != ZMK_EV_EVENT_BUBBLE) {
                return ret;
            }
        }
    }
    if (mock_downstream_position_listener != NULL) {
        return mock_downstream_position_listener(eh);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

int mock_zmk_event_raise_at(zmk_event_t *eh, const struct zmk_listener *l) {
    if (eh == NULL) {
        return 0;
    }
    if (eh->kind == MOCK_ZMK_EVENT_POSITION) {
        int start_idx = 0;
        if (l != NULL) {
            for (int i = 0; i < mock_position_listener_count; i++) {
                if (mock_position_listeners[i] == l) {
                    start_idx = i;
                    break;
                }
            }
        }
        return dispatch_position_from(eh, start_idx);
    }
    return 0;
}

void mock_dispatch_keycode_event(uint8_t usage_page, uint32_t keycode,
                                 uint8_t implicit_modifiers, bool state,
                                 int64_t timestamp) {
    struct zmk_keycode_state_changed ev = {
        .usage_page = usage_page,
        .keycode = keycode,
        .implicit_modifiers = implicit_modifiers,
        .state = state,
        .timestamp = timestamp,
    };
    zmk_event_t holder = {
        .kind = MOCK_ZMK_EVENT_KEYCODE,
        .data = &ev,
    };
    for (int i = 0; i < mock_keycode_listener_count; i++) {
        if (mock_keycode_listeners[i] != NULL &&
            mock_keycode_listeners[i]->callback != NULL) {
            int ret = mock_keycode_listeners[i]->callback(&holder);
            if (ret != ZMK_EV_EVENT_BUBBLE) {
                break;
            }
        }
    }
}

void mock_dispatch_position_event(uint32_t position, bool state,
                                  int64_t timestamp) {
    struct zmk_position_state_changed_event ev = {
        .header = {
            .kind = MOCK_ZMK_EVENT_POSITION,
            .data = NULL,
        },
        .data = {
            .position = position,
            .state = state,
            .timestamp = timestamp,
        },
    };
    (void)dispatch_position_from(&ev.header, 0);
}

#endif /* CHORDIS_ADAPTER_HOST_TEST */
