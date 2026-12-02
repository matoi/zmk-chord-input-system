/*
 * Copyright (c) 2026 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 *
 * NICOLA passthrough-word behavior.
 *
 * Temporarily switches NICOLA keys to ASCII passthrough mode.
 * While active, NICOLA character keys invoke the binding at the same position
 * on the default layer (detected via chordis_should_passthrough()).
 *
 * On activation, taps a configurable IME keycode (default: LANG2 /
 * japanese_eisuu) to switch the IME from kana to alphabet input mode
 * during an active composition.
 *
 * Deactivates automatically when a non-continuation key is pressed.
 * Continuation keys: A-Z, 0-9, modifier keys, and user-configurable
 * continue-list entries.
 *
 * The continue-list and strict-modifiers semantics are compatible with
 * zmk-shift-word.
 */

#define DT_DRV_COMPAT zmk_behavior_chord_input_passthrough_word

#include <errno.h>

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>

#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/keys.h>
#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <dt-bindings/zmk/hid_usage.h>
#include <dt-bindings/zmk/hid_usage_pages.h>
#include <zmk-chordis/chordis_engine.h>
#include <zmk-chordis/passthrough_state.h>
#include <zmk-chordis/passthrough_word_defaults.h>
#include <zmk-chordis/release_retry.h>
#include <zmk-chordis/sources.h>
#include <zmk-chordis/state.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

/* zmk_key_param backport (same as zmk-shift-word) */
#ifndef ZMK_KEY_PARAM_DECODE
struct zmk_key_param {
    zmk_mod_flags_t modifiers;
    uint8_t page;
    uint16_t id;
};

#define ZMK_KEY_PARAM_DECODE(param)                                                                \
    (struct zmk_key_param) {                                                                       \
        .modifiers = SELECT_MODS(param), .page = ZMK_HID_USAGE_PAGE(param),                        \
        .id = ZMK_HID_USAGE_ID(param),                                                             \
    }
#endif /* ZMK_KEY_PARAM_DECODE */

struct key_list {
    size_t size;
    struct zmk_key_param keys[];
};

struct behavior_cdis_pt_word_config {
    bool has_explicit_ime_keycode;
    uint32_t ime_keycode;         /* keycode to tap on activation (e.g. LANG2) */
    bool has_explicit_ime_restore_keycode;
    uint32_t ime_restore_keycode; /* keycode to tap on deactivation (e.g. LANG1) */
    const struct key_list *continue_keys;
    bool strict_modifiers;
};

struct behavior_cdis_pt_word_data {
    bool active;
    uint8_t saved_source_id;
};

static int pt_word_keycode_state_changed_listener(const zmk_event_t *eh);

ZMK_LISTENER(behavior_cdis_pt_word, pt_word_keycode_state_changed_listener);
ZMK_SUBSCRIPTION(behavior_cdis_pt_word, zmk_keycode_state_changed);

/* Collect all instances for the listener to iterate */
#define GET_DEV(inst) DEVICE_DT_INST_GET(inst),
static const struct device *devs[] = {DT_INST_FOREACH_STATUS_OKAY(GET_DEV)};

static bool is_alpha(uint16_t usage_page, uint32_t keycode) {
    if (usage_page != HID_USAGE_KEY) {
        return false;
    }
    return keycode >= HID_USAGE_KEY_KEYBOARD_A &&
           keycode <= HID_USAGE_KEY_KEYBOARD_Z;
}

static bool is_numeric(uint16_t usage_page, uint32_t keycode) {
    if (usage_page != HID_USAGE_KEY) {
        return false;
    }
    return ((keycode >= HID_USAGE_KEY_KEYBOARD_1_AND_EXCLAMATION &&
             keycode <= HID_USAGE_KEY_KEYBOARD_0_AND_RIGHT_PARENTHESIS) ||
            (keycode >= HID_USAGE_KEY_KEYPAD_1_AND_END &&
             keycode <= HID_USAGE_KEY_KEYPAD_0_AND_INSERT)) ||
           keycode == HID_USAGE_KEY_KEYPAD_00 || keycode == HID_USAGE_KEY_KEYPAD_000;
}

static bool pt_word_is_mod(uint16_t usage_page, uint32_t keycode) {
    if (usage_page != HID_USAGE_KEY) {
        return false;
    }
    return (keycode >= HID_USAGE_KEY_KEYBOARD_LEFTCONTROL &&
            keycode <= HID_USAGE_KEY_KEYBOARD_RIGHT_GUI);
}

static bool mod_pair_satisfied(zmk_mod_flags_t required, zmk_mod_flags_t actual,
                               zmk_mod_flags_t pair_mask) {
    if ((required & pair_mask) == 0) {
        return true;
    }
    return (actual & pair_mask) != 0;
}

static bool key_list_modifiers_match(zmk_mod_flags_t required,
                                     zmk_mod_flags_t actual,
                                     bool strict_modifiers) {
    /* Treat left/right variants of the same modifier symmetrically so keys
     * such as UNDERSCORE (encoded as LS(MINUS)) match right-Shift + MINUS. */
    if (!mod_pair_satisfied(required, actual, MOD_LSFT | MOD_RSFT) ||
        !mod_pair_satisfied(required, actual, MOD_LCTL | MOD_RCTL) ||
        !mod_pair_satisfied(required, actual, MOD_LALT | MOD_RALT) ||
        !mod_pair_satisfied(required, actual, MOD_LGUI | MOD_RGUI)) {
        return false;
    }
    if (strict_modifiers) {
        /* Reject unrequested non-Shift modifiers (e.g. Ctrl+- / Cmd+-) even
         * when the continue-list entry itself specifies no modifiers. */
        if ((required & (MOD_LCTL | MOD_RCTL)) == 0 &&
            (actual & (MOD_LCTL | MOD_RCTL)) != 0) {
            return false;
        }
        if ((required & (MOD_LALT | MOD_RALT)) == 0 &&
            (actual & (MOD_LALT | MOD_RALT)) != 0) {
            return false;
        }
        if ((required & (MOD_LGUI | MOD_RGUI)) == 0 &&
            (actual & (MOD_LGUI | MOD_RGUI)) != 0) {
            return false;
        }
    }
    return true;
}

static bool key_list_contains(const struct key_list *list, uint16_t usage_page,
                              uint32_t usage_id, zmk_mod_flags_t modifiers,
                              bool strict_modifiers) {
    for (size_t i = 0; i < list->size; i++) {
        const struct zmk_key_param *key = &list->keys[i];
        if (key->page == usage_page && key->id == usage_id &&
            key_list_modifiers_match(key->modifiers, modifiers,
                                     strict_modifiers)) {
            return true;
        }
    }
    return false;
}

static bool pt_word_should_continue(const struct behavior_cdis_pt_word_config *cfg,
                                    struct zmk_keycode_state_changed *ev) {
    zmk_mod_flags_t explicit_mods = zmk_hid_get_explicit_mods();
    zmk_mod_flags_t modifiers = ev->implicit_modifiers | explicit_mods;
    bool bypass_builtin = cfg->strict_modifiers && explicit_mods;

    if (pt_word_is_mod(ev->usage_page, ev->keycode)) {
        return true;
    }

    if (!bypass_builtin) {
        if (is_alpha(ev->usage_page, ev->keycode) ||
            is_numeric(ev->usage_page, ev->keycode)) {
            return true;
        }
    }

    return key_list_contains(cfg->continue_keys, ev->usage_page, ev->keycode,
                             modifiers, cfg->strict_modifiers);
}

static void deactivate_state_only(struct behavior_cdis_pt_word_data *data) {
    if (!data->active) {
        return;
    }
    data->active = false;
    chordis_pt_word_state_release();
    chordis_passthrough_state_release();
}

static void pt_word_deactivate_all_silent(void) {
    for (size_t i = 0; i < ARRAY_SIZE(devs); i++) {
        struct behavior_cdis_pt_word_data *data =
            (struct behavior_cdis_pt_word_data *)devs[i]->data;
        if (data->active) {
            LOG_DBG("passthrough-word: silently deactivated");
            deactivate_state_only(data);
        }
    }
}

static const struct behavior_driver_api behavior_cdis_pt_word_driver_api;

static int pt_word_init(const struct device *dev) {
    (void)dev;
    chordis_pt_word_register_silent_deactivate(pt_word_deactivate_all_silent);
    chordis_register_behavior_api(&behavior_cdis_pt_word_driver_api,
                                  CHORDIS_BINDING_OTHER_CHORDIS, NULL);
    return 0;
}

static uint32_t resolve_pt_word_activate_keycode(
    const struct behavior_cdis_pt_word_config *cfg) {
    if (cfg->has_explicit_ime_keycode) {
        return cfg->ime_keycode;
    }
    const struct chordis_input_source *src0 = chordis_source_find(0);
    if (src0 != NULL) {
        return src0->keycode;
    }
    return cfg->ime_keycode;
}

static uint32_t resolve_pt_word_restore_keycode(
    const struct behavior_cdis_pt_word_config *cfg, uint8_t saved_source_id) {
    if (cfg->has_explicit_ime_restore_keycode) {
        return cfg->ime_restore_keycode;
    }
    if (saved_source_id > 0 && saved_source_id != CHORDIS_SOURCE_UNMAPPED) {
        const struct chordis_input_source *saved = chordis_source_find(saved_source_id);
        if (saved != NULL) {
            return saved->keycode;
        }
    }
    return cfg->ime_restore_keycode;
}

static void deactivate(struct behavior_cdis_pt_word_data *data,
                       const struct behavior_cdis_pt_word_config *cfg,
                       int64_t timestamp) {
    if (!data->active) {
        return;
    }

    uint8_t saved_source_id = data->saved_source_id;
    deactivate_state_only(data);
    LOG_DBG("passthrough-word deactivated");

    /*
     * Restore synchronously. When deactivation was triggered by a
     * non-continuation key, the nested restore keycode event therefore reaches
     * HID before the original key continues bubbling; the terminator belongs to
     * the restored input-source context by design.
     */
    uint32_t restore_kc = resolve_pt_word_restore_keycode(cfg, saved_source_id);
    if (restore_kc != 0) {
        LOG_DBG("passthrough-word: tapping restore keycode 0x%08x (src=%u)",
                restore_kc, saved_source_id);
        raise_zmk_keycode_state_changed_from_encoded(restore_kc, true, timestamp);
        raise_zmk_keycode_state_changed_from_encoded(restore_kc, false, timestamp);
    }
    chordis_state_publish();
}

static int pt_word_keycode_state_changed_listener(const zmk_event_t *eh) {
    struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (ev == NULL || !ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    for (size_t i = 0; i < ARRAY_SIZE(devs); i++) {
        struct behavior_cdis_pt_word_data *data =
            (struct behavior_cdis_pt_word_data *)devs[i]->data;
        if (!data->active) {
            continue;
        }

        const struct behavior_cdis_pt_word_config *cfg = devs[i]->config;

        if (!pt_word_should_continue(cfg, ev)) {
            LOG_DBG("passthrough-word: deactivating for 0x%02X - 0x%02X",
                    ev->usage_page, ev->keycode);
            deactivate(data, cfg, ev->timestamp);
        }
    }

    return ZMK_EV_EVENT_BUBBLE;
}

/* Binding press: toggle active state */
static int pt_word_binding_pressed(struct zmk_behavior_binding *binding,
                                   struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct behavior_cdis_pt_word_config *cfg = dev->config;
    struct behavior_cdis_pt_word_data *data =
        (struct behavior_cdis_pt_word_data *)dev->data;

    if (data->active) {
        if (chordis_binding_release_pending()) {
            LOG_ERR("passthrough-word: deactivation suppressed while binding release is pending");
            return -EAGAIN;
        }
        deactivate(data, cfg, event.timestamp);
    } else {
        /* Changing the IME and passthrough state is an external-binding
         * boundary. Commit pending kana while the kana IME context is still
         * active, before LANG2 or provider activation can reinterpret it. */
        int ret =
            chordis_engine_commit_before_external_binding(event.timestamp);
        if (ret < 0) {
            LOG_ERR("passthrough-word: activation commit failed err=%d", ret);
            return ret;
        }

        /* Remember the active source before temporarily switching to ASCII so
         * deactivation restores the original source's keycode when not overridden.
         * If no non-zero source is active (e.g. layer opened via &to), infer the
         * first registered source owning the current layer. */
        uint8_t saved_source_id = chordis_get_current_source_id();
        if (saved_source_id == 0 && event.layer > 0) {
            uint8_t inferred = chordis_source_id_for_layer((uint8_t)event.layer);
            if (inferred != CHORDIS_SOURCE_UNMAPPED) {
                saved_source_id = inferred;
            }
        }
        for (size_t i = 0; i < ARRAY_SIZE(devs); i++) {
            if (devs[i] == dev) {
                continue;
            }
            struct behavior_cdis_pt_word_data *other =
                (struct behavior_cdis_pt_word_data *)devs[i]->data;
            if (other->active) {
                LOG_DBG("passthrough-word: replacing active instance");
                saved_source_id = other->saved_source_id;
                deactivate_state_only(other);
            }
        }

        /* Tap the IME keycode first, before setting active — otherwise
         * the listener would see this keycode and immediately deactivate. */
        uint32_t activate_kc = resolve_pt_word_activate_keycode(cfg);
        if (activate_kc != 0) {
            LOG_DBG("passthrough-word: tapping IME keycode 0x%08x", activate_kc);
            raise_zmk_keycode_state_changed_from_encoded(
                activate_kc, true, event.timestamp);
            raise_zmk_keycode_state_changed_from_encoded(
                activate_kc, false, event.timestamp);
        }

        data->saved_source_id = saved_source_id;
        data->active = true;
        chordis_passthrough_state_acquire();
        chordis_pt_word_state_acquire();
        chordis_state_publish();
        LOG_DBG("passthrough-word activated");
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int pt_word_binding_released(struct zmk_behavior_binding *binding,
                                    struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_cdis_pt_word_driver_api = {
    .binding_pressed = pt_word_binding_pressed,
    .binding_released = pt_word_binding_released,
};

#define KEY_LIST_ITEM(i, n, prop) ZMK_KEY_PARAM_DECODE(DT_INST_PROP_BY_IDX(n, prop, i))

#define PROP_KEY_LIST(n, prop)                                                                     \
    COND_CODE_1(DT_NODE_HAS_PROP(DT_DRV_INST(n), prop),                                            \
                ({                                                                                 \
                    .size = DT_INST_PROP_LEN(n, prop),                                             \
                    .keys = {LISTIFY(DT_INST_PROP_LEN(n, prop), KEY_LIST_ITEM, (, ), n, prop)},    \
                }),                                                                                \
                ({.size = 0}))

#define PT_WORD_INST(n)                                                                            \
    static struct behavior_cdis_pt_word_data behavior_cdis_pt_word_data_##n = {                \
        .active = false,                                                                           \
        .saved_source_id = 0,                                                                      \
    };                                                                                             \
    static const struct key_list pt_word_continue_list_##n =                                       \
        PROP_KEY_LIST(n, continue_list);                                                           \
    static const struct behavior_cdis_pt_word_config                                             \
        behavior_cdis_pt_word_config_##n = {                                                     \
            .has_explicit_ime_keycode = DT_INST_NODE_HAS_PROP(n, ime_keycode),                     \
            .ime_keycode = DT_INST_PROP_OR(                                                       \
                n, ime_keycode, CHORDIS_PT_WORD_DEFAULT_IME_KEYCODE),                             \
            .has_explicit_ime_restore_keycode =                                                    \
                DT_INST_NODE_HAS_PROP(n, ime_restore_keycode),                                     \
            .ime_restore_keycode = DT_INST_PROP_OR(                                               \
                n, ime_restore_keycode, CHORDIS_PT_WORD_DEFAULT_IME_RESTORE_KEYCODE),             \
            .continue_keys = &pt_word_continue_list_##n,                                           \
            .strict_modifiers = DT_INST_PROP(n, strict_modifiers),                                 \
        };                                                                                         \
    BEHAVIOR_DT_INST_DEFINE(n, pt_word_init, NULL, &behavior_cdis_pt_word_data_##n,              \
                            &behavior_cdis_pt_word_config_##n, POST_KERNEL,                      \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,                                   \
                            &behavior_cdis_pt_word_driver_api);

DT_INST_FOREACH_STATUS_OKAY(PT_WORD_INST)

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
