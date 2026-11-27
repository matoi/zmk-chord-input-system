/* Host adapter-test stub for <zephyr/init.h> */
#pragma once

#define POST_KERNEL 0
#define APPLICATION 1
#define CONFIG_KERNEL_INIT_PRIORITY_DEFAULT 40
#define CONFIG_APPLICATION_INIT_PRIORITY    90

#define _CDIS_INIT_CAT2(a, b) a##b
#define CDIS_INIT_CAT2(a, b) _CDIS_INIT_CAT2(a, b)

#define SYS_INIT(fn, level, prio)                                    \
    static void __attribute__((constructor))                         \
    CDIS_INIT_CAT2(__test_sys_init_, fn)(void) {                     \
        (void)(fn)();                                                \
    }
