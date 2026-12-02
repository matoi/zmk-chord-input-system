/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * Endpoint IDs (for zmk,chord-input-profile) and &cdis_layer mode constants.
 * Safe to include from both Devicetree (.dts/.dtsi/.keymap) and C sources.
 */

#pragma once

/* Endpoint IDs matching Host Input Source Sync sender encoding */
#define CDIS_EP_USB              0x00
#define CDIS_EP_BLE_BASE         0x10
#define CDIS_EP_BLE_MAX          0x1F
#define CDIS_EP_BLE(n)           (CDIS_EP_BLE_BASE + (n))
#define CDIS_EP_UNKNOWN          0xFF

#define CDIS_EP_MAX_BLE_PROFILES 16
#define CDIS_EP_SLOT_USB         0
#define CDIS_EP_SLOT_BLE(n)      (1 + (n))
#define CDIS_EP_SLOT_COUNT       (1 + CDIS_EP_MAX_BLE_PROFILES)

/* &cdis_layer <mode> parameter constants */
#define CDIS_LAYER_TOGGLE  0
#define CDIS_LAYER_ENABLE  1
#define CDIS_LAYER_DISABLE 2

/* &cdis_prof <arg> parameter constants (0..254 = explicit profile-id) */
#define CDIS_PROF_NEXT  0x100
#define CDIS_PROF_PREV  0x101
#define CDIS_PROF_RESET 0x102
