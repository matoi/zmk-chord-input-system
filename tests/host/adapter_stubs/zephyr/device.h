/* Host adapter-test stub for <zephyr/device.h> */
#pragma once

#include <stdbool.h>
#include <stddef.h>

struct device {
    const char *name;
    const void *config;
    void       *data;
    const void *api;
};

static inline bool device_is_ready(const struct device *dev) {
    return dev != NULL;
}

void mock_register_device(const struct device *dev);
