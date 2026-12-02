# Reference

This document is the configuration reference for chordis behaviors, macros, and
Devicetree properties. The normative input rules and output ordering are defined
in the Japanese [Chordis Input Specification](chordis-spec.md).

Japanese version: [reference.md](reference.md)

## Presets

```dts
#include <behaviors/cdis-naginata.dtsi>
#include <behaviors/cdis-nicola.dtsi>
#include <behaviors/cdis-shingeta.dtsi>

&cdis_layout_naginata { layers = <LAYER_NAGINATA>; };
&cdis_layout_nicola   { layers = <LAYER_NICOLA>; };
&cdis_layout_shingeta { layers = <LAYER_SHINGETA>; };
```

All presets include the shared, include-guarded `cdis-common.dtsi`, so they
can be included together in the same keymap to run multiple chord-input layouts
on separate layers without node collisions.

The Naginata preset includes character behaviors (`&cdis_ng_*`), center-shift
thumb behaviors (`&cdis_ng_thumb_l` / `&cdis_ng_thumb_r`), the
`cdis_layout_naginata` layout node, and `zmk,chord-input-combo-set` nodes for
yōon, dakuten, handakuten, small-kana, gairaion, and special 2-key combos. The
NICOLA preset includes all 43 character behaviors of the standard layout (32
kana/punctuation keys on rows D/C/B + 11 NICOLA-J/F number/symbol keys on row E,
`&cdis_nc_*`), left/right thumb behaviors (`&cdis_nc_thumb_l` / `&cdis_nc_thumb_r`),
and the `cdis_layout_nicola` layout node (`thumb-shift-mode = "oneshot"`, combos
disabled). The Shin-Geta preset represents thumb-less character-shift layouts
with all 43 keys (32 main-row keys including `:`/`'` = `&cdis_sg_bspc` + 11
number-row keys, `&cdis_sg_*`), the `cdis_layout_shingeta` layout node
(`default-combo-match-mode = "unshifted-only"`, `timeout-ms = <1>`,
`combo-max-gap-ms = <80>`), and four `zmk,chord-input-combo-set` nodes for
middle-finger, ring-finger, yōon, and number-row shifts (109 2-key combos total).

See [Getting Started](getting-started.en.md) for layout macros and minimal
keymaps, and the [Naginata Preset Cheatsheet](naginata-cheatsheet.md) /
[NICOLA Preset Cheatsheet](nicola-cheatsheet.md) /
[Shin-Geta Preset Cheatsheet](shingeta-cheatsheet.md) (Japanese) for layout
diagrams and complete key tables.

## Core Behaviors

| binding | purpose | parameter |
| --- | --- | --- |
| `&cdis_src` | switch to the specified input source (layer + OS keycode) | `source-id` |
| `&cdis_layer` | toggle / enable / disable source layer activation for the active endpoint | `CDIS_LAYER_TOGGLE` / `ENABLE` / `DISABLE` |
| `&cdis_nc_thumb_l` / `r` | NICOLA left / right thumb shift (`shift 0` / `shift 1`) | tap-binding parameter |
| `&cdis_ng_thumb_l` / `r` | Naginata center-shift thumbs (both `shift 0`) | tap-binding parameter |
| `&cdis_pt_word` | temporary ASCII passthrough (defined by `cdis-common.dtsi`) | none |
| `&cdis_pt_hold` | default-layer passthrough while held (no IME switch, defined by `cdis-common.dtsi`) | none |
| `&cdis_nc_*` / `&cdis_ng_*` / `&cdis_sg_*` | preset or user-defined character (`&cdis_sg_bspc` is a passthrough wrapper) | none |

The layer-placement constraint and exact behavior are normative in the
[Chordis Input Specification](chordis-spec.md).

Public Devicetree compatibles:

| compatible | binding cells | purpose |
| --- | ---: | --- |
| `zmk,behavior-chord-input` | 0 | character |
| `zmk,behavior-chord-input-kana` | 1 | direct kana-ID output |
| `zmk,behavior-chord-input-thumb` | 1 | shift and standalone tap |
| `zmk,behavior-chord-input-source` | 1 | input source switching (`&cdis_src <source-id>`) |
| `zmk,behavior-chord-input-layer` | 1 | source layer enable/disable (`&cdis_layer <mode>`) |
| `zmk,behavior-chord-input-passthrough` | 0 | external-binding wrapper |
| `zmk,behavior-chord-input-passthrough-hold` | 0 | default-layer passthrough while held |
| `zmk,behavior-chord-input-passthrough-word` | 0 | temporary ASCII mode |
| `zmk,chord-input-config` | none | global configuration (shared features & defaults) |
| `zmk,chord-input-layout` | none | per-layout configuration (`layers` / `combo-sets` / timing & hold-tap overrides) |
| `zmk,chord-input-combo-set` | none | named character-combo set (`child-binding` entries) |
| `zmk,chord-input-profile` | none | per-endpoint profile (`endpoints` / `suppress-layer-default` + child sources) |
| `zmk,chord-input-source` | none | input source definition (`source-id` / `layer` / `keycode`) |

## Character Behaviors

### Rearranging a layout

To change positions without changing character faces, reorder the bindings in
the keymap:

```dts
nicola_layer {
    bindings = <
        &cdis_nc_kuten  &cdis_nc_ka &cdis_nc_ta &cdis_nc_ko &cdis_nc_sa
        &cdis_nc_u      &cdis_nc_si &cdis_nc_te &cdis_nc_ke &cdis_nc_se
        &cdis_nc_period &cdis_nc_hi &cdis_nc_su &cdis_nc_hu &cdis_nc_he
        &cdis_nc_thumb_l SPACE   &cdis_nc_thumb_r SPACE
    >;
};
```

### Overriding faces

An existing node can be overridden after including a preset:

```dts
#include <behaviors/cdis-nicola.dtsi>

&cdis_nc_ka {
    keys = <KANA_KA KANA_E KANA_GI>;
};
```

`keys` takes 3–5 values in the form
`<unshifted shift0 shift1 [shift2] [shift3]>` (kana IDs, combo markers,
`KANA_NONE`, or raw ZMK keycodes via `CDIS_KEY()`). Constants are declared by
`<zmk-chordis/keys.h>`.

### Defining characters

```dts
#include <zmk-chordis/keys.h>
#include <zmk-chordis/chord-input-map.h>

/ {
    behaviors {
        CHORD_INPUT_BEHAVIOR(my_wa, KANA_WA, KANA_WO, KANA_NN)
        CHORD_INPUT_BEHAVIOR4(my_ka, KANA_KA, KANA_GA, KANA_E, KANA_KYA)
        CHORD_INPUT_BEHAVIOR5(my_ta, KANA_TA, KANA_DA, KANA_RI, KANA_TYA, KANA_NONE)
    };
};
```

These create `&cdis_my_wa`, `&cdis_my_ka`, and `&cdis_my_ta`.

### Raw keycodes

Use `CDIS_KEY()` to encode a ZMK keycode as a character face:

```dts
CHORD_INPUT_BEHAVIOR5(
    my_bspc,
    CDIS_KEY(BSPC), KANA_SA, KANA_NONE, KANA_NONE, KANA_NONE
)
```

## Thumb Behaviors

Preset thumb behaviors invoke `&kp` when tapped and take its parameter from the
keymap. Each preset defines its own thumb nodes so presets never collide:

```dts
/* NICOLA */
&cdis_nc_thumb_l SPACE
&cdis_nc_thumb_r SPACE

/* Naginata */
&cdis_ng_thumb_l SPACE
&cdis_ng_thumb_r SPACE
```

Override `bindings` to select another tap behavior:

```dts
&cdis_nc_thumb_r {
    bindings = <&mkp>;
};
```

The thumb node's `side` is `"left"`, `"right"`, `"shift2"`, or `"shift3"`.
`bindings` selects the behavior invoked for a standalone tap. In the Naginata
preset, both `&cdis_ng_thumb_l` and `&cdis_ng_thumb_r` use `side = "left"`
(`shift 0`) so either thumb acts as the center shift.

## Built-In Hold-Tap

Add a hold action to an existing character:

```dts
&cdis_nc_si {
    hold-behavior = <&kp>;
    hold-param = <LSHFT>;
    tapping-term-ms = <220>;
    quick-tap-ms = <150>;
};
```

Or define a separate node:

```dts
CHORD_INPUT_BEHAVIOR_HT(si_lshft, KANA_SI, KANA_A, KANA_ZI, &kp, LSHFT)
```

Available helpers are `CHORD_INPUT_BEHAVIOR_HT`,
`CHORD_INPUT_BEHAVIOR_HT_T`, `CHORD_INPUT_BEHAVIOR4_HT`,
`CHORD_INPUT_BEHAVIOR4_HT_T`, `CHORD_INPUT_BEHAVIOR5_HT`, and
`CHORD_INPUT_BEHAVIOR5_HT_T`.

Character-node hold-tap properties:

| property | default | purpose |
| --- | ---: | --- |
| `hold-behavior` | absent | behavior invoked on hold |
| `hold-param` | absent | parameter passed to the hold behavior |
| `flavor` | `"inherit"` | `"inherit"` / `"balanced"` / `"tap-preferred"`; `"inherit"` uses active layout or global `default-hold-tap-flavor` (default `"balanced"`) |
| `tapping-term-ms` | `0` | per-key value; `0` inherits layout/global |
| `quick-tap-ms` | `0` | per-key value (press-timestamp based, same prior position); `0` inherits layout/global, `1` disables per key |
| `require-prior-idle-ms` | `0` | per-key value (press-timestamp based); `0` inherits layout/global, `1` disables per key |
| `hold-after-partner-release-ms` | `0` | grace period after combo/thumb conflict partner release (ms); `0` inherits layout/global, `1` minimizes |
| `hold-trigger-key-positions` | empty | ZMK-compatible positional hold-tap trigger positions |
| `hold-trigger-on-release` | `false` | defer positional check until partner release (effective value is `per-key \|\| layout \|\| global`) |

The decision rules, inheritance, and boundary cases are defined in the
[Chordis Input Specification](chordis-spec.md).

## Passthrough

### Explicit behaviors

Non-Chordis keys placed on the chord-input layer directly or reached via
`&trans` (such as `&kp ENTER`, `&lt`, `&mt`, `&mo`) automatically flush any
pending kana via the position event listener before invoking the external
behavior. Using `&trans` to expose default-layer external keys therefore works
out of the box.

To place a chord-input-layer-specific modifier or layer behavior that falls
through to the default layer when passthrough is active, wrap it with
`ZMK_NC_PASSTHROUGH`:

```dts
#include <zmk-chordis/helpers.h>

ZMK_NC_PASSTHROUGH(cdis_lctrl, bindings = <&kp LCTRL>;)
```

Place `&cdis_lctrl` in the keymap.
The generated node's `bindings` property selects the inner binding invoked
when passthrough is inactive.

Once any modifier or passthrough state is active, other `ZMK_NC_PASSTHROUGH`
keys also fall through to the default layer at the same position. Stacking two
modifiers placed at chord-input-layer-only positions is therefore not supported
(stacking works when the same modifiers occupy those positions on the default
layer).

### Passthrough word

```dts
&cdis_pt_word {
    continue-list = <UNDERSCORE BACKSPACE DELETE MINUS SPACE>;
    ime-keycode = <LANG2>;
    ime-restore-keycode = <LANG1>;
    strict-modifiers;
};
```

| property | purpose |
| --- | --- |
| `continue-list` | additional keycodes that keep the mode active |
| `ime-keycode` | IME key on activation; defaults to `source-id = 0`'s `keycode` (`LANG2` if unregistered); `0` disables it |
| `ime-restore-keycode` | IME key on deactivation; defaults to the saved pre-activation source's `keycode` (`LANG1` if unregistered); `0` disables it |
| `strict-modifiers` | check alphanumerics against `continue-list` while modified |

### Passthrough hold (`&cdis_pt_hold`)

Enables default-layer passthrough while held without switching the OS IME or
changing active layers. Useful for accessing default-layer mouse buttons or
hold behaviors from a Chord Input layer (defined by both presets).

```dts
/* Place on a thumb or utility position on the Chord Input layer */
&cdis_pt_hold
```

### Stateful behaviors

```dts
#include <zmk-chordis/helpers.h>

ZMK_CDIS_BOUNDARY(cdis_caps_word, bindings = <&caps_word>;)

&cdis_config {
    passthrough-behaviors = <&caps_word &shift_word>;
};
```

Each target must implement the provider ABI: its device data begins with
`bool active`. See the [Chordis Input Specification](chordis-spec.md) for the
external-provider ABI, pre-activation commit requirement, and explicit C API.

To activate or toggle `&caps_word` or `&shift_word` from the Chord Input layer,
wrap it with `ZMK_CDIS_BOUNDARY` (a `zmk,behavior-chord-input-passthrough`
instance with `boundary-only;` set) and place the generated binding (e.g.
`&cdis_caps_word`) in the keymap. A `boundary-only` wrapper never falls through
to the default layer while passthrough is active; it always commits pending
kana and invokes its inner binding.

## Global Configuration

```dts
&cdis_config {
    timeout-ms = <150>;
    combo-timeout-ms = <300>;
    sequential-ratio-threshold = <3>;
    sequential-min-overlap-ms = <20>;
    thumb-watchdog-ms = <5000>;

    default-hold-tap-flavor = "balanced";
    default-hold-trigger-on-release;
    default-tapping-term-ms = <180>;
    default-quick-tap-ms = <120>;
    default-require-prior-idle-ms = <100>;
    hold-after-partner-release-ms = <30>;

    auto-off-keys = <
        (MOD_LCTL|MOD_RCTL) X
        (MOD_LCTL|MOD_RCTL) S
        (MOD_LALT|MOD_RALT) X
    >;
    /* Defaults to source-id = 0's keycode (LANG2 if unregistered); 0 disables emission */
    auto-off-ime-keycode = <LANG2>;
};
```

| property | DTS default | valid range |
| --- | ---: | ---: |
| `timeout-ms` | 100 | 1–300 |
| `combo-timeout-ms` | 300 | 1–1000 |
| `combo-max-gap-ms` | 0 | 0–1000 |
| `combo-sequential-ratio-threshold` | 1 | 0–5 |
| `combo-sequential-min-overlap-ms` | 20 | 0–500 |
| `combo-commit-mode` | `"on-release"` | `"on-release"` / `"on-press"` |
| `default-combo-match-mode` | `"any-face"` | `"any-face"` / `"unshifted-only"` / `"active-face-only"` / `"shifted-only"` |
| `sequential-ratio-threshold` | 2 | 1–5 |
| `sequential-min-overlap-ms` | 20 | 0–500 |
| `thumb-shift-mode` | `"continuous"` | `"oneshot"` / `"continuous"` |
| `thumb-watchdog-ms` | 5000 | 1000–60000 |
| `default-hold-tap-flavor` | `"balanced"` | `"balanced"` / `"tap-preferred"` |
| `default-hold-trigger-on-release` | `false` | boolean |
| `default-tapping-term-ms` | 200 | 1–60000 |
| `default-quick-tap-ms` | 0 | 0–60000 |
| `default-require-prior-idle-ms` | 0 | 0–60000 |
| `hold-after-partner-release-ms` | 30 | 0–60000 |

`auto-off-keys` is a sequence of `(modifier mask, encoded keycode)` pairs.
`auto-off-ime-keycode` configures the IME alphanumeric keycode tapped when
auto-off completes (defaults to `source-id = 0`'s `keycode`, or `LANG2` if
unregistered; `0` disables emission).
`sequential-ratio-threshold` is a dimensionless multiplier applied to the
overlap duration in thumb-shift sequential detection; it is not a millisecond value.
`thumb-shift-mode` selects the prefix thumb-shift model: `"oneshot"` (default in
the NICOLA preset) implements NICOLA-conformant one-shot consumption, S5 buffering,
thumb–char–thumb repartitioning, and symmetric sequential detection; `"continuous"`
(default in the Naginata preset and when omitted in DTS) provides SandS-style
continuous shift with immediate emission.
Character-combo rollover controls:
- `combo-max-gap-ms`: optional press-to-press gap upper bound (ms); `0` uses `combo-timeout-ms`.
- `combo-sequential-min-overlap-ms` / `combo-sequential-ratio-threshold`: on a crossing release (`key1 ON → key2 ON → key1 OFF`), if `overlap < min-overlap` or `gap > overlap × ratio`, the engine treats it as sequential rollover (commits `key1` standalone and keeps `key2` in `CHAR_WAIT`). The default `ratio = 1` matches Naginata-style (`overlap >= gap`); `0` disables each check. Nested releases (`key2` released before `key1`) always resolve as a combo.
- `combo-commit-mode`: selects when a matched 2-key combo commits. `"on-release"` (default) holds the pair until release, a 3rd key, a thumb, or timeout so crossing-rollover checks apply. `"on-press"` emits immediately on the 2nd press and frees both trackers whenever neither key is an undecided hold-tap and the pair cannot extend to a 3-key chain or direct 3-key combo (use `combo-max-gap-ms` to guard against rollover).
Semantic relationships among these properties are defined in the
[Chordis Input Specification](chordis-spec.md).

## Per-Layout Config (`zmk,chord-input-layout`) & Combo Sets (`zmk,chord-input-combo-set`)

### Per-Layout Configuration (`zmk,chord-input-layout`)

To coexist multiple chord-input layout layers (e.g., NICOLA and Naginata) in
one keymap, define up to 8 `zmk,chord-input-layout` nodes assigning each ZMK
layer to its own timing rules, thumb-shift mode, hold-tap defaults, and combo
sets:

```dts
#include <behaviors/cdis-nicola.dtsi>
#include <behaviors/cdis-naginata.dtsi>

&cdis_layout_nicola {
    layers = <LAYER_NICOLA>;
    timeout-ms = <90>;
    /* Optionally share a preset combo set on NICOLA as well: */
    /* combo-sets = <&cdis_combos_youon>; */
};

&cdis_layout_naginata {
    layers = <LAYER_NAGINATA>;
    combo-max-gap-ms = <80>;
};
```

| property | required / default | purpose |
| --- | --- | --- |
| `layers` | **required** | array of ZMK layer indices (`> 0`, within keymap layer count; duplicates across layouts fail the build) |
| `combo-sets` | optional (none = combos disabled) | ordered phandle list of `zmk,chord-input-combo-set` nodes enabled on this layout (**first-listed wins**); sets may be shared across layouts with per-layout overrides placed earlier |
| All timing / thumb-shift / combo / hold-tap properties from `cdis_config` | optional (inherits `cdis_config`) | per-layout overrides (`default-hold-trigger-on-release` ORs `per-key \|\| layout \|\| global`) |

### Character Combos (`zmk,chord-input-combo-set`)

All character combos are declared as children of `zmk,chord-input-combo-set`
nodes (up to 32 sets), using ZMK's `child-binding` style. Reordered duplicates
are unnecessary. `keys` accepts 2 entries for a 2-key combo or 3 entries for a
direct 3-key combo (no 2-key intermediate output; lengths other than 2–3 fail
the build). Specify exactly one of `result` (kana ID or `CDIS_KEY()` raw
keycode) or `bindings` (a single ZMK behavior binding tapped on match).

```dts
/ {
    my_custom_combos: my_custom_combos {
        compatible = "zmk,chord-input-combo-set";

        my_combo_syo: my_combo_syo {
            keys = <KANA_SI KANA_YO>;
            result = <KANA_SYO>;
            /* Omit to inherit default-combo-match-mode from layout / cdis_config */
            match-mode = "any-face";
        };

        my_combo_ti2: my_combo_ti2 {
            keys = <KANA_TE KANA_HANDAKUTEN_R KANA_I>;
            result = <KANA_TI2>;
        };

        my_combo_eisu: my_combo_eisu {
            keys = <KANA_KA KANA_SMALL_TU>;
            bindings = <&cdis_src 0>;
            match-mode = "unshifted-only";
        };
    };
};

&cdis_layout_naginata {
    layers = <LAYER_NAGINATA>;
    combo-sets = <
        &cdis_combos_youon
        &cdis_combos_dakuten
        &cdis_combos_kogaki
        &cdis_combos_gairaion
        &cdis_combos_naginata_special
        &my_custom_combos
    >;
};
```

`match-mode` accepts `"any-face"` (all 5 faces), `"unshifted-only"` (unshifted
`keys[0]` + `keys[0]` only), `"active-face-only"` (`keys[0]` + `keys[0]` when
unshifted; active shift face + active shift face when shifted), or
`"shifted-only"` (shifted contexts only).

To disable an individual preset combo globally across all layouts, set
`status = "disabled";` after including the preset (for example,
`&cdis_combo_ng_eisu { status = "disabled"; };`). To add a combo directly to an
existing preset set, reopen its node (e.g.,
`&cdis_combos_naginata_special { my_combo { ... }; };`).

To override or cancel specific combos from a shared set on **one layout only**,
define a layout-specific `zmk,chord-input-combo-set` and place it **earlier** in
that layout's `combo-sets` list (first-listed set wins for each unordered `keys`
tuple, regardless of `match-mode`). Specify `result = <KANA_NONE>;` to cancel a
2-key or direct 3-key combo for that layout (canceled entries are also excluded
from `is_combo_candidate` bitmaps so they do not add combo wait latency):

```dts
/ {
    my_nicola_override: my_nicola_override {
        compatible = "zmk,chord-input-combo-set";

        override_kya {
            keys = <KANA_KI KANA_YA>;
            result = <KANA_KYU>;
        };

        cancel_nya {
            keys = <KANA_NI KANA_YA>;
            result = <KANA_NONE>;
        };
    };
};

&cdis_layout_nicola {
    layers = <LAYER_NICOLA>;
    combo-sets = <&my_nicola_override &cdis_combos_youon>;
};
```

#### Interaction and precedence with standard ZMK combos (`zmk,combos`)

Standard ZMK combos without `layers` are enabled on every layer and run ahead
of `keymap` (Chordis behaviors) in ZMK's event pipeline (unless an undecided
Chordis built-in hold-tap is actively capturing events, position events bubble
straight into ZMK's `combo` listener).

- **Standard ZMK combos always take precedence on collisions**: if a standard
  ZMK combo shares an exact pair or a subset of a 3-key Chordis character combo
  (e.g., a 2-key ZMK combo `A+B` vs. a 3-key Chordis combo `A+B+C`), ZMK
  consumes the keys within its `timeout-ms` before Chordis sees them (and if
  pressed slower than ZMK's `timeout-ms` but within Chordis's window, the
  Chordis combo can still fire, causing speed-dependent splits in behavior).
- **No external-key auto-flush for ZMK combos on Chordis character keys**:
  Chordis's external-key auto-flush (spec §9) checks whether the pressed
  position's effective binding is external, so a ZMK combo triggered on Chordis
  character positions does not automatically flush pending kana before invoking
  non-Chordis bindings such as `&kp ENTER` or `&kp BSPC` (behaviors that flush
  themselves, such as `&cdis_src`, are unaffected).
- **Recommended practice**: set `layers = <...>;` on standard ZMK combos to
  exclude chord-input layers. If you want the same action via a character chord
  on a chord-input layer, declare it in a `zmk,chord-input-combo-set` using
  `result = <CDIS_KEY(...)>;` or `bindings = <&...>;`. If you intentionally
  share a standard ZMK combo on a chord-input layer, keep its `key-positions`
  disjoint from the active layout's `combo-sets`.

## Kconfig

| symbol | default | range | purpose |
| --- | ---: | ---: | --- |
| `CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS` | 512 | 1–1024 | upper bound on registered character combos (build-time check) |
| `CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS` | 16 | 1–64 | character combos using `bindings` |
| `CONFIG_ZMK_CHORDIS_MAX_TRACKERS` | 10 | 2–32 | entries in each tracker table |
| `CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS` | 8 | 4–32 | max captured events during undecided hold-tap |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC` | `n` | `y`/`n` | enable opt-in host IME sync over vendor HID (central only) |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE` | `"HID_1"` | string | USB HID device claimed for host IME sync (when `CONFIG_ZMK_USB=y`) |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS` | 500 | 100–5000 | on-demand liveness probe (`EVT(SYNC_REQ)`) timeout in ms |
| `CONFIG_ZMK_CHORDIS_TIMING_TRACE` | `y` | `y`/`n` | enable non-blocking runtime keystroke timing telemetry (`CMD_TRACE_CTL`/`RSP_TRACE`) over vendor HID (depends on `ZMK_CHORDIS_HOST_SYNC`) |
| `CONFIG_ZMK_CHORDIS_TIMING_TRACE_QUEUE_SIZE` | 16 | 4–64 | outbound queue capacity for `RSP_TRACE` packets (excess trace packets are dropped rather than blocking input) |

Each enabled character combo uses 20 bytes in Flash (RODATA), and the RAM search
bitmaps (3 bits/entry) are statically sized at compile time to the exact compiled
DT combo count, so raising the ceiling reserves zero unused Flash or RAM. The
tracker limit independently sizes the logical-character, physical-character, and
physical-thumb tables.

### Related ZMK Kconfig options (recommended for BLE / Split setups)

The following are standard ZMK / Zephyr Kconfig symbols that can be tuned in
your keyboard (or split central) `.conf` file without modifying ZMK source code.
They help avoid dropped HID reports during multi-kana romaji bursts over BLE,
especially alongside pointing devices or host IME sync (see
[Design and Architecture](design.md) for details):

| symbol | ZMK default | suggested | purpose |
| --- | ---: | ---: | --- |
| `CONFIG_ZMK_BLE_KEYBOARD_REPORT_QUEUE_SIZE` | 20 | 40 | BLE keyboard HID report queue depth (absorbs multi-kana bursts) |
| `CONFIG_BT_L2CAP_TX_BUF_COUNT` | 5 (Split Central) | 8 | BLE L2CAP TX buffers (eases contention with pointing / host sync) |
| `CONFIG_ZMK_SPLIT_BLE_CENTRAL_POSITION_QUEUE_SIZE` | 5 | 10 | Split peripheral-to-central position event queue (split central only) |

## Input Source Definitions (`zmk,chord-input-source`) & Endpoint Profiles (`zmk,chord-input-profile`)

`&cdis_src <source-id>`, `&cdis_layer <mode>`, and host input source sync share
named `zmk,chord-input-source` Devicetree nodes (up to 16 sources per profile).

Top-level `zmk,chord-input-source` nodes define the default (fallback) profile
shared by all endpoints. To customize keycodes, layers, or initial layer
suppression per endpoint (`CDIS_EP_USB` / `CDIS_EP_BLE(n)`, `n = 0..15`), group
child `zmk,chord-input-source` nodes under `zmk,chord-input-profile` (up to 8
profiles):

```dts
#include <zmk-chordis/keys.h> /* CDIS_EP_USB / CDIS_EP_BLE(n) / CDIS_LAYER_* / CDIS_PROF_* */

/ {
    cdis_profile_mac: cdis_profile_mac {
        compatible = "zmk,chord-input-profile";
        profile-id = <0>;
        label = "Mac Naginata";
        endpoints = <CDIS_EP_USB CDIS_EP_BLE(0)>;

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <LANG2>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <LANG1>; };
    };

    cdis_profile_win: cdis_profile_win {
        compatible = "zmk,chord-input-profile";
        profile-id = <1>;
        label = "Win Naginata";
        endpoints = <CDIS_EP_BLE(1)>;

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <INT5>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <INT4>; };
    };

    /* Omitting endpoints defines the default (fallback) profile */
    cdis_profile_default: cdis_profile_default {
        compatible = "zmk,chord-input-profile";
        profile-id = <2>;
        label = "Default";
        suppress-layer-default;

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <LANG2>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <LANG1>; };
    };
};
```

| property | required / default | purpose |
| --- | --- | --- |
| `profile-id` (profile) | optional (`0..=254`, sequential if omitted) | numeric profile ID targeted by `&cdis_prof <id>` and `chordis-bridge` (duplicates and `255` fail the build) |
| `label` (profile) | optional (UTF-8, max 24 bytes) | display label reported to `chordis-bridge` menus and name-based selection |
| `endpoints` (profile) | optional (fallback if omitted) | array of endpoint IDs (`CDIS_EP_USB`, `CDIS_EP_BLE(0..15)`) using this profile by default |
| `suppress-layer-default` (profile) | optional (boolean, default `false`) | initial and reset layer-suppression state for matching endpoints |
| `source-id` (source) | required (`0..=254`) | numeric input source ID (duplicates within a profile and `255` fail the build); `0` is the baseline ASCII source, `1..=254` are symmetric |
| `layer` (source) | optional (default `0`) | keyboard layer (`0` = default layer) |
| `keycode` (source) | required | single ZMK encoded keycode tapped by `&cdis_src` (set explicitly to `0` or `NONE` for no OS keycode) |

Place `&cdis_src 0` (ASCII), `&cdis_src 1` (Japanese), and optionally
`&cdis_layer CDIS_LAYER_TOGGLE` / `CDIS_LAYER_ENABLE` / `CDIS_LAYER_DISABLE` and
`&cdis_prof <profile-id>` / `CDIS_PROF_NEXT` / `CDIS_PROF_PREV` / `CDIS_PROF_RESET`
in your keymap. Dynamic profile switching works on both USB and BLE even when
`CONFIG_ZMK_CHORDIS_HOST_SYNC=n`.

## Host Input Source Sync (Opt-In, Protocol v4)

Add `snippet: chordis-host-sync-hid` to your central build target in
`build.yaml`, and define your input sources using `zmk,chord-input-source` /
`zmk,chord-input-profile` nodes as shown above. If the active profile defines no
non-default `layer > 0` sources, the build still succeeds and automatic layer
switching is safely disabled (source ID sync only). Hosts without
`chordis-bridge` installed continue to work manually via `&cdis_src <id>`,
`&cdis_layer <mode>`, and `&cdis_prof <arg>` using the exact same profile definitions.

- **Multi-source / multi-layer mapping & dynamic profile sync**:
  Protocol v4 (20-byte fixed binary) receives numeric host input source IDs (`0..=254`, or `0xFF` for
  unmapped sources), `SUPPRESS_LAYER`, `SET_PROFILE`, and `GET_PROFILE` (UTF-8 labels), mirrors
  keyboard `&cdis_layer` and `&cdis_prof` switches back to the host UI via `EVT`, and performs
  on-demand liveness probing (default 500 ms) on `&cdis_src`, `&cdis_layer`, `&cdis_prof`, and
  endpoint switches so the keyboard automatically recovers to standalone operation if
  `chordis-bridge` stops responding.
- **Standalone normal-layout use (`CONFIG_ZMK_BEHAVIOR_CHORDIS=n`)**:
  `CONFIG_ZMK_CHORDIS_HOST_SYNC=y` can also be enabled on non-Chordis keyboards
  without defining any `zmk,chord-input-source` nodes; numeric `source_id` /
  `ime_on` sync, default-layer `auto-off-keys`, ZMK events, and any optional
  `zmk,chord-input-source` layer mappings still operate.
- **Public C API & ZMK Event** (available from core regardless of `CONFIG_ZMK_CHORDIS_HOST_SYNC`):
  - `chordis_get_state(struct chordis_state *out)` / `chordis_state_pack_flags()` (`<zmk-chordis/state.h>`): unified state snapshot for the active endpoint (`source_id`, `active_layer`, `endpoint`, `profile_id`, `ime_on`, `layer_suppressed`, `helper_known`, `pt_word`, `pending_off`, `source_registered`, `no_source_layers`)
  - `zmk_chordis_state_changed` event (`<zmk-chordis/events/state_changed.h>`, carrying `struct chordis_state state` and changed-field bitmask `uint16_t changed`)
  - Host Sync helpers: `chordis_host_sync_is_helper_known(ep)` / `chordis_host_sync_get_source_id()` / `chordis_host_sync_is_ime_on()` / `chordis_host_sync_is_layer_suppressed()` (`<zmk-chordis/host_sync.h>`)
- On BLE-only boards (`CONFIG_ZMK_USB=n`), set `CONFIG_ZMK_CHORDIS_HOST_SYNC=y`
  directly in your `.conf` instead of using the USB-counting snippet.
- When combining with another module that claims `HID_1` (such as `zmk-raw-hid`
  or `zmk-gaze-switch`), set `CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE="HID_2"`
  and raise `CONFIG_USB_HID_DEVICE_COUNT` accordingly.

See [Host IME Sync Specification](host-ime-sync-spec.md) (Japanese) and the
[Chordis Input Specification](chordis-spec.md) for protocol and behavioral
details.

## Related Documents

- [Chordis Input Specification](chordis-spec.md) (Japanese)
- [Host IME Sync Specification](host-ime-sync-spec.md) (Japanese)
- [Getting Started](getting-started.en.md)
- [Naginata Preset Cheatsheet](naginata-cheatsheet.md) (Japanese)
- [NICOLA Preset Cheatsheet](nicola-cheatsheet.md) (Japanese)
- [Design and Architecture](design.md) (Japanese)
