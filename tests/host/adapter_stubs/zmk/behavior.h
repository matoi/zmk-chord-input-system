/* Host adapter-test stub for <zmk/behavior.h> */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <zephyr/device.h>

struct zmk_behavior_binding {
    const char *behavior_dev;
    uint32_t    param1;
    uint32_t    param2;
};

struct zmk_behavior_binding_event {
    uint32_t layer;
    uint32_t position;
    int64_t  timestamp;
};

int zmk_behavior_invoke_binding(const struct zmk_behavior_binding *binding,
                                struct zmk_behavior_binding_event event,
                                bool pressed);

const struct device *zmk_behavior_get_binding(const char *name);
