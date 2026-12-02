# Getting Started

This guide shows the minimum setup for using a chordis preset in a plain ZMK
keymap overlay. See the Japanese [Chordis Input Specification](chordis-spec.md)
for normative behavior and [Reference](reference.en.md) for all settings.

Japanese version: [getting-started.md](getting-started.md)

## Prerequisites

1. Add this module to the ZMK build through `west.yml` or `ZMK_EXTRA_MODULES`.
2. Put the host Japanese IME in romaji input mode.
3. Place the chord-input layer directly above the default layer.

```c
#define LAYER_BASE 0
#define LAYER_CDIS 1
#define LAYER_NUM 2
#define LAYER_FN 3
```

The chord-input layer must remain below temporary higher layers. See “3.1 General
layout rules” and “7. Layer and IME” in the [Chordis Input Specification](chordis-spec.md).

## Naginata Preset

```dts
#include <behaviors/cdis-naginata.dtsi>

#define LAYER_BASE 0
#define LAYER_NAGINATA 1

&cdis_layout_naginata {
    layers = <LAYER_NAGINATA>;
};

/ {
    cdis_src_abc: cdis_src_abc {
        compatible = "zmk,chord-input-source";
        source-id = <0>;
        layer = <LAYER_BASE>;
        keycode = <LANG2>;
    };

    cdis_src_ja: cdis_src_ja {
        compatible = "zmk,chord-input-source";
        source-id = <1>;
        layer = <LAYER_NAGINATA>;
        keycode = <LANG1>;
    };

    keymap {
        compatible = "zmk,keymap";

        base_layer {
            bindings = <
                /* Normal bindings for the keyboard */
                &cdis_src 1
            >;
        };

        naginata_layer {
            bindings = <
                CDIS_NAGINATA_LT  CDIS_NAGINATA_RT
                CDIS_NAGINATA_LM  CDIS_NAGINATA_RM
                CDIS_NAGINATA_LB  CDIS_NAGINATA_RB
                &cdis_src 1
                CDIS_NAGINATA_LH  CDIS_NAGINATA_RH
                &cdis_src 0
            >;
        };
    };
};
```

The `CDIS_NAGINATA_*` macros expand to five-key left/right blocks and thumb
bindings. Add intervening bindings to fit the physical layout, or place the
individual `&cdis_ng_*` bindings directly.

This preset implements Naginata (v18 Top Edition), including character
behaviors, center-shift thumbs, yōon, dakuten, handakuten, small-kana,
gairaion, and special 2-key combos (`V+M`→`RET`, `F+G`→`&cdis_src 0`,
`H+J`→`&cdis_src 1`). Some faces produce cursor or backspace keycodes.
See the [Naginata Preset Cheatsheet](naginata-cheatsheet.md) (Japanese)
for the layout diagram and full combo tables.

## NICOLA Preset

```dts
#include <behaviors/cdis-nicola.dtsi>

#define LAYER_BASE 0
#define LAYER_NICOLA 1

&cdis_layout_nicola {
    layers = <LAYER_NICOLA>;
};

/ {
    cdis_src_abc: cdis_src_abc {
        compatible = "zmk,chord-input-source";
        source-id = <0>;
        layer = <LAYER_BASE>;
        keycode = <LANG2>;
    };

    cdis_src_ja: cdis_src_ja {
        compatible = "zmk,chord-input-source";
        source-id = <1>;
        layer = <LAYER_NICOLA>;
        keycode = <LANG1>;
    };

    keymap {
        compatible = "zmk,keymap";

        base_layer {
            bindings = <
                /* Normal bindings for the keyboard */
                &cdis_src 1
            >;
        };

        nicola_layer {
            bindings = <
                /* Example for a 12-column board with a number row (pad extra columns with &trans) */
                CDIS_NICOLA_LN  CDIS_NICOLA_RN  &trans
                CDIS_NICOLA_LT  CDIS_NICOLA_RT
                CDIS_NICOLA_LM  CDIS_NICOLA_RM  &trans  &trans
                CDIS_NICOLA_LB  CDIS_NICOLA_RB  &trans  &trans
                &cdis_src 1
                CDIS_NICOLA_LH  CDIS_NICOLA_RH
                &cdis_src 0
            >;
        };
    };
};
```

The `CDIS_NICOLA_*` macros expand to the full NICOLA layout (32 kana/punctuation
keys on rows D/C/B with the 2018.11 errata + 11 NICOLA-J/F number/symbol keys on
row E, totaling 43 character keys plus left/right thumbs). Block widths are
**5 + 6** (`LN`/`RN`), **5 + 7** (`LT`/`RT`, including `D11` touten and `D12`
dakuten), and **5 + 5** (`LM`/`RM`, `LB`/`RB`). On compact split keyboards (such
as 5×3 per side), omit the E-row and `D11`/`D12` and place individual
`&cdis_nc_*` bindings directly to match your matrix. See the
[NICOLA Preset Cheatsheet](nicola-cheatsheet.md) (Japanese) for the layout
diagram and full key table; deliberate differences from the original NICOLA
standard are recorded in the [Chordis Input Specification](chordis-spec.md).

## Shin-Geta Preset

```dts
#include <behaviors/cdis-shingeta.dtsi>

#define LAYER_BASE 0
#define LAYER_SHINGETA 1

&cdis_layout_shingeta {
    layers = <LAYER_SHINGETA>;
    /* Uncomment for press-time eager 2-key combo output (DvorakJ style) */
    /* combo-commit-mode = "on-press"; */
};

/ {
    cdis_src_abc: cdis_src_abc {
        compatible = "zmk,chord-input-source";
        source-id = <0>;
        layer = <LAYER_BASE>;
        keycode = <LANG2>;
    };

    cdis_src_ja: cdis_src_ja {
        compatible = "zmk,chord-input-source";
        source-id = <1>;
        layer = <LAYER_SHINGETA>;
        keycode = <LANG1>;
    };

    keymap {
        compatible = "zmk,keymap";

        base_layer {
            bindings = <
                /* Normal bindings for the keyboard */
                &cdis_src 1
            >;
        };

        shingeta_layer {
            bindings = <
                /* Example for an 11-column board with a number row (thumbs stay completely free) */
                CDIS_SHINGETA_LN  CDIS_SHINGETA_RN
                CDIS_SHINGETA_LT  CDIS_SHINGETA_RT
                CDIS_SHINGETA_LM  CDIS_SHINGETA_RM
                CDIS_SHINGETA_LB  CDIS_SHINGETA_RB  &trans
                &cdis_src 1       &trans            &cdis_src 0
            >;
        };
    };
};
```

The `CDIS_SHINGETA_*` macros expand to the full Shin-Geta layout (32 main-row keys
+ 11 number-row keys, totaling 43 keys) without using any thumb-shift keys. Block
widths are **5 + 6** (`LN`/`RN`, `LT`/`RT`, `LM`/`RM`) and **5 + 5** (`LB`/`RB`).
On compact boards without a number row, omit `LN`/`RN` and optionally drop
`&cdis_combos_shingeta_numrow` from `combo-sets` while adding alternative small-kana
bindings. See the [Shin-Geta Preset Cheatsheet](shingeta-cheatsheet.md) (Japanese)
for the layout diagrams and full 43-key / 109-combo tables.

## Common Additions

### Add a character hold action

```dts
&cdis_nc_si {
    hold-behavior = <&kp>;
    hold-param = <LSHFT>;
    tapping-term-ms = <220>;
    quick-tap-ms = <150>;
};
```

Use the built-in hold-tap properties instead of wrapping a chord-input
character in a regular ZMK `&mt`.

### Add a modifier

```dts
#include <zmk-chordis/helpers.h>

ZMK_NC_PASSTHROUGH(cdis_lctrl, bindings = <&kp LCTRL>;)
```

Place the generated `&cdis_lctrl`, rather than a naked `&kp LCTRL`, on the
chord-input layer.

### Auto-off

```dts
&cdis_config {
    auto-off-keys = <
        (MOD_LCTL|MOD_RCTL) X
        (MOD_LCTL|MOD_RCTL) S
    >;
};
```

### Passthrough word

Place the preset's `&cdis_pt_word` at any keymap position. To customize its
continuation list:

```dts
&cdis_pt_word {
    continue-list = <UNDERSCORE BACKSPACE DELETE MINUS SPACE>;
};
```

### Recommended ZMK Kconfig for BLE / Split setups (optional)

Because romaji output emits multiple keystrokes per kana (2–10 HID reports
including press and release), rapid chorded bursts over BLE—especially when
combined with a pointing device or `chordis-host-sync-hid`—benefit from raising
ZMK's standard BLE queue/buffer Kconfig options in your keyboard (or split
central) `.conf` file (no ZMK source changes required):

```kconfig
# Expand BLE keyboard HID report queue (default 20 -> 40)
CONFIG_ZMK_BLE_KEYBOARD_REPORT_QUEUE_SIZE=40
# Increase BLE L2CAP TX buffers (helps with split / pointing / host sync contention)
CONFIG_BT_L2CAP_TX_BUF_COUNT=8
# Expand split peripheral-to-central key event queue (split central only; default 5 -> 10)
CONFIG_ZMK_SPLIT_BLE_CENTRAL_POSITION_QUEUE_SIZE=10
```

For exact behavior and additional properties, follow the links from
[Reference](reference.en.md) to the
[Chordis Input Specification](chordis-spec.md).

## First Checks

1. Confirm that `&cdis_src 1` activates both the target layer and the IME.
2. Test a character alone, both thumb shifts, and a thumb tap.
3. Confirm that `&cdis_src 0` returns to the default layer and ASCII mode.
4. If used, test character combos, built-in hold-tap, and passthrough in turn.

IME changes made independently by the OS or an application cannot update the
firmware layer. Keeping `&cdis_src 1` and `&cdis_src 0` reachable from the
chord-input layer provides manual recovery.

## Next

- [Chordis Input Specification](chordis-spec.md) (Japanese): input decisions,
  output ordering, and differences from NICOLA
- [Reference](reference.en.md): customization and configuration
- [Design and Architecture](design.md) (Japanese): implementation structure
