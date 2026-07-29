/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>

#include <zmk/behavior.h>

/**
 * Invoke a binding release and retain a private copy for delayed retry when
 * the provider reports a transient failure.
 */
int chordis_binding_release_or_defer(
    const struct zmk_behavior_binding *binding,
    struct zmk_behavior_binding_event event);

/** True while any deferred release can still affect modifier/layer state. */
bool chordis_binding_release_pending(void);
