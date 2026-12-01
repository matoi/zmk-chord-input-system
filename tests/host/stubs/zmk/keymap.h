/*
 * Host test stub for <zmk/keymap.h>.
 *
 * Slice D-1.5: hold_commit_handler queries the base-layer binding at the plain
 * tracker's position to emit Cmd+X-style passthrough. The mock implementation
 * lives in mock_runtime.c — tests populate it via mock_set_keymap_binding().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zmk/behavior.h>

typedef uint8_t zmk_keymap_layer_id_t;
typedef uint8_t zmk_keymap_layer_index_t;

#define ZMK_KEYMAP_LAYER_ID_INVAL UINT8_MAX

zmk_keymap_layer_id_t zmk_keymap_layer_default(void);
zmk_keymap_layer_id_t zmk_keymap_layer_index_to_id(zmk_keymap_layer_index_t layer_index);
bool zmk_keymap_layer_active(zmk_keymap_layer_id_t layer);
zmk_keymap_layer_index_t zmk_keymap_highest_layer_active(void);

const struct zmk_behavior_binding *
zmk_keymap_get_layer_binding_at_idx(zmk_keymap_layer_id_t layer, uint8_t binding_idx);

int zmk_keymap_layer_activate(zmk_keymap_layer_id_t layer);
int zmk_keymap_layer_deactivate(zmk_keymap_layer_id_t layer);
