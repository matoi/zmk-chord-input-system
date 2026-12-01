/*
 * Mock runtime — exposes capture buffers and timer control to tests.
 *
 * The engine emits HID keycodes and invokes behavior bindings through the
 * stub headers; the implementations live in mock_runtime.c and route output
 * here. Tests inspect the captured events and drive timer firing manually.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include <zephyr/kernel.h>  /* for struct k_work_delayable */

/* ── Captured events ──────────────────────────────────────── */

enum mock_event_kind {
    MOCK_EVT_KEYCODE_PRESS,
    MOCK_EVT_KEYCODE_RELEASE,
    MOCK_EVT_BINDING_PRESS,
    MOCK_EVT_BINDING_RELEASE,
};

struct mock_event {
    enum mock_event_kind kind;
    uint32_t             value;     /* encoded keycode, or binding param1 */
    int64_t              timestamp;
    const char          *behavior_dev;
    uint32_t             layer;
};

#define MOCK_EVENT_LOG_SIZE 64

extern struct mock_event mock_event_log[MOCK_EVENT_LOG_SIZE];
extern int               mock_event_count;
extern int               mock_verbose;
extern uint8_t           mock_explicit_mods;
extern int64_t           mock_now_ms;
extern int               mock_binding_press_error;
extern int               mock_binding_release_error;
extern int               mock_layer_activate_error;
extern int               mock_layer_deactivate_error;
extern uint32_t          mock_active_layers_mask;
extern int               mock_layer_activate_count;
extern int               mock_layer_deactivate_count;
extern bool              mock_dispatch_emitted_keycodes;
extern bool              mock_e2e_behavior_effects;

void mock_reset(void);
void mock_set_time(int64_t now_ms);
void mock_advance_time(int64_t now_ms);

/* ── Mock keymap (D-1.5: base-layer binding lookup) ───────── */

#define MOCK_KEYMAP_SIZE 64
#define MOCK_KEYMAP_LAYERS 8

/* Register a base-layer binding for a given position. The hold_commit_handler
 * looks this up via zmk_keymap_get_layer_binding_at_idx() to emit the
 * passthrough press+release for the plain combo partner B. */
void mock_set_keymap_binding(uint8_t position, const char *behavior_dev,
                             uint32_t param1);
void mock_set_layer_keymap_binding(uint8_t layer, uint8_t position,
                                   const char *behavior_dev, uint32_t param1);
void mock_clear_keymap_bindings(void);

/* ── Timer control ────────────────────────────────────────── *
 * The engine schedules at most a few delayable works. We track up to
 * MAX_TIMERS active timers; tests fire them manually.
 */
#define MOCK_MAX_TIMERS 16

struct mock_timer_slot {
    struct k_work_delayable *work;
    bool                     active;
    int                      delay_ms;
    int64_t                  due_at_ms;
};

extern struct mock_timer_slot mock_timers[MOCK_MAX_TIMERS];

/* Fire the most-recently-scheduled active timer (= the one engine is waiting on).
 * Returns true if a timer was fired. */
bool mock_fire_pending_timer(void);

/* Fire a specific timer slot (advanced use). */
bool mock_fire_timer_slot(int idx);

/* ── Pretty-printing helpers for assertions ──────────────── */

const char *mock_event_kind_name(enum mock_event_kind k);
void        mock_dump_log(void);

#ifdef CHORDIS_ADAPTER_HOST_TEST
#include <zephyr/device.h>
#include <zmk/event_manager.h>

void mock_register_device(const struct device *dev);
void mock_register_zmk_keycode_state_changed_listener(const struct zmk_listener *l);
void mock_register_zmk_position_state_changed_listener(const struct zmk_listener *l);
void mock_set_downstream_position_listener(zmk_listener_cb_t cb);
int  mock_zmk_event_raise_at(zmk_event_t *eh, const struct zmk_listener *l);
void mock_dispatch_keycode_event(uint8_t usage_page, uint32_t keycode,
                                 uint8_t implicit_modifiers, bool state,
                                 int64_t timestamp);
void mock_dispatch_position_event(uint32_t position, bool state,
                                  int64_t timestamp);

struct mock_ext_pt_provider_data {
    bool active;
};

extern struct mock_ext_pt_provider_data mock_ext_pt_provider_state;
extern const struct device mock_ext_pt_provider;
#endif
