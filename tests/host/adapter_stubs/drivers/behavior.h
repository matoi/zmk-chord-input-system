/* Host adapter-test stub for <drivers/behavior.h> */
#pragma once

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/sys/util.h>
#include <zmk/behavior.h>
#include "chordis_adapter_dt.h"

#define ZMK_BEHAVIOR_OPAQUE      0
#define ZMK_BEHAVIOR_TRANSPARENT 1

struct behavior_driver_api {
    int (*binding_pressed)(struct zmk_behavior_binding *binding,
                           struct zmk_behavior_binding_event event);
    int (*binding_released)(struct zmk_behavior_binding *binding,
                            struct zmk_behavior_binding_event event);
};

#define BEHAVIOR_DT_INST_DEFINE(n, init_fn, pm, data_ptr, cfg_ptr, level, prio, api_ptr)          \
    const struct device CDIS_CAT4(__test_dev_, DT_DRV_COMPAT, _, n) = {                           \
        .name = DEVICE_DT_NAME(DT_DRV_INST(n)),                                                   \
        .config = (cfg_ptr),                                                                      \
        .data = (data_ptr),                                                                       \
        .api = (api_ptr),                                                                         \
    };                                                                                            \
    static void __attribute__((constructor))                                                      \
    CDIS_CAT4(__test_reg_dev_, DT_DRV_COMPAT, _, n)(void) {                                       \
        mock_register_device(&CDIS_CAT4(__test_dev_, DT_DRV_COMPAT, _, n));                       \
        int (*__init_cb)(const struct device *) = (init_fn);                                      \
        if (__init_cb != NULL) {                                                                  \
            (void)__init_cb(&CDIS_CAT4(__test_dev_, DT_DRV_COMPAT, _, n));                        \
        }                                                                                         \
    }
