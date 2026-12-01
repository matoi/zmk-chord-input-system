/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/behavior.h>

#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/release_retry.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define CHORDIS_RELEASE_RETRY_MS 10
#define CHORDIS_RELEASE_RETRY_MAX_ATTEMPTS 100

#ifndef CONFIG_ZMK_CHORDIS_MAX_TRACKERS
#define CONFIG_ZMK_CHORDIS_MAX_TRACKERS 10
#endif
#define CHORDIS_RELEASE_RETRY_SLOTS CONFIG_ZMK_CHORDIS_MAX_TRACKERS

struct chordis_release_retry_slot {
    struct zmk_behavior_binding_event event;
    struct zmk_behavior_binding binding;
    uint8_t attempts;
    bool pending;
    bool retrying;
};

static struct chordis_release_retry_slot retry_slots[CHORDIS_RELEASE_RETRY_SLOTS];
static struct k_work_delayable retry_work;
static bool retry_work_initialized;
K_MUTEX_DEFINE(retry_mutex);

static void retry_handler(struct k_work *work);

static void ensure_retry_work_initialized_locked(void) {
    if (!retry_work_initialized) {
        k_work_init_delayable(&retry_work, retry_handler);
        retry_work_initialized = true;
    }
}

static bool any_pending_locked(void) {
    for (int i = 0; i < CHORDIS_RELEASE_RETRY_SLOTS; i++) {
        if (retry_slots[i].pending) {
            return true;
        }
    }
    return false;
}

static void retry_handler(struct k_work *work) {
    (void)work;

    for (int i = 0; i < CHORDIS_RELEASE_RETRY_SLOTS; i++) {
        struct zmk_behavior_binding binding;
        struct zmk_behavior_binding_event event;

        k_mutex_lock(&retry_mutex, K_FOREVER);
        if (!retry_slots[i].pending || retry_slots[i].retrying) {
            k_mutex_unlock(&retry_mutex);
            continue;
        }
        retry_slots[i].retrying = true;
        binding = retry_slots[i].binding;
        event = retry_slots[i].event;
        k_mutex_unlock(&retry_mutex);

        int ret = zmk_behavior_invoke_binding(&binding, event, false);

        k_mutex_lock(&retry_mutex, K_FOREVER);
        if (ret >= 0) {
            retry_slots[i].pending = false;
            retry_slots[i].attempts = 0;
            retry_slots[i].binding.behavior_dev = NULL;
            LOG_DBG("deferred binding release succeeded: pos=%d", event.position);
        } else {
            retry_slots[i].attempts++;
            if (retry_slots[i].attempts >= CHORDIS_RELEASE_RETRY_MAX_ATTEMPTS) {
                LOG_ERR("deferred binding release abandoned after %u attempts: "
                        "pos=%d err=%d",
                        retry_slots[i].attempts, event.position, ret);
                retry_slots[i].pending = false;
                retry_slots[i].attempts = 0;
                retry_slots[i].binding.behavior_dev = NULL;
            } else {
                LOG_ERR("deferred binding release failed: pos=%d err=%d; "
                        "retrying (%u/%u)",
                        event.position, ret, retry_slots[i].attempts,
                        CHORDIS_RELEASE_RETRY_MAX_ATTEMPTS);
            }
        }
        retry_slots[i].retrying = false;
        k_mutex_unlock(&retry_mutex);
    }

    k_mutex_lock(&retry_mutex, K_FOREVER);
    bool still_pending = any_pending_locked();
    if (still_pending) {
        k_work_reschedule(&retry_work, K_MSEC(CHORDIS_RELEASE_RETRY_MS));
    }
    k_mutex_unlock(&retry_mutex);

    if (!still_pending) {
        chordis_engine_resume_after_binding_release();
    }
}

int chordis_binding_release_or_defer(
    const struct zmk_behavior_binding *binding,
    struct zmk_behavior_binding_event event) {
    int ret = zmk_behavior_invoke_binding(binding, event, false);
    if (ret >= 0) {
        return ret;
    }

    k_mutex_lock(&retry_mutex, K_FOREVER);
    ensure_retry_work_initialized_locked();
    struct chordis_release_retry_slot *slot = NULL;
    for (int i = 0; i < CHORDIS_RELEASE_RETRY_SLOTS; i++) {
        if (!retry_slots[i].pending && !retry_slots[i].retrying) {
            slot = &retry_slots[i];
            break;
        }
    }
    if (slot == NULL) {
        LOG_ERR("binding release retry table full: pos=%d err=%d",
                event.position, ret);
        k_mutex_unlock(&retry_mutex);
        return -ENOSPC;
    }
    slot->pending = true;
    slot->retrying = false;
    slot->attempts = 0;
    slot->binding = *binding;
    slot->event = event;
    k_work_reschedule(&retry_work, K_MSEC(CHORDIS_RELEASE_RETRY_MS));
    k_mutex_unlock(&retry_mutex);

    return ret;
}

bool chordis_binding_release_pending(void) {
    k_mutex_lock(&retry_mutex, K_FOREVER);
    bool pending = any_pending_locked();
    k_mutex_unlock(&retry_mutex);
    return pending;
}
