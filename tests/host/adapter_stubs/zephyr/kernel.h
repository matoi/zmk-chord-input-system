/* Host adapter-test stub for <zephyr/kernel.h> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include <zephyr/sys/util.h>
#include "chordis_adapter_dt.h"

struct k_work;
typedef void (*k_work_handler_t)(struct k_work *work);

struct k_work_delayable {
    k_work_handler_t handler;
    bool             scheduled;
    int              delay_ms;
};

#define K_MSEC(ms) (ms)
#define K_FOREVER (-1)

struct k_mutex {
    int lock_count;
};

#define K_MUTEX_DEFINE(name) struct k_mutex name = {0}

static inline int k_mutex_lock(struct k_mutex *mutex, int timeout) {
    (void)timeout;
    mutex->lock_count++;
    return 0;
}

static inline int k_mutex_unlock(struct k_mutex *mutex) {
    if (mutex->lock_count > 0) {
        mutex->lock_count--;
    }
    return 0;
}

void k_work_init_delayable(struct k_work_delayable *w, k_work_handler_t h);
int  k_work_schedule(struct k_work_delayable *w, int delay);
int  k_work_reschedule(struct k_work_delayable *w, int delay);
int  k_work_cancel_delayable(struct k_work_delayable *w);
int64_t k_uptime_get(void);
