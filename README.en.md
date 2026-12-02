# zmk-chord-input-system

A ZMK module for Japanese chorded and thumb-shift input. It provides a shared
input engine plus NICOLA, Naginata, and Shin-Geta presets.

Japanese version: [README.md](README.md)

## Features

- NICOLA, Naginata, Shin-Geta (thumb-less character-shift), and custom layouts
- Up to four shifts and five faces per character key
- Thumb shifts and character-character combos (per-layout release or press-time commit)
- Combo-aware built-in hold-tap
- Passthrough for shortcuts, words, and stateful behaviors
- Split and unibody ZMK keyboards
- Optional host OS IME synchronization over vendor Raw HID (USB + BLE, paired with [chordis-bridge](https://github.com/matoi/chordis-bridge))

The host Japanese IME must use romaji input mode. Chordis does not perform
kana-to-kanji conversion. Standard HID keyboard reports cannot detect OS-side
IME changes on their own, but enabling opt-in Host IME Sync
(`chordis-host-sync-hid` snippet + `chordis-bridge`) keeps the Chord Input
layer, `auto-off-keys`, and ZMK IME state events synchronized automatically
while preserving full manual operation on hosts without the helper.

Exact behavior and deliberate differences from the original NICOLA standard
are defined in the Japanese
[Chordis Input Specification](docs/chordis-spec.md).

## Naginata Preset Layout (v18 Top Edition)

Base layout provided by the built-in Naginata preset (`cdis-naginata.dtsi`),
based on Toshihiko Ooka's [Naginata layout](https://oookaworks.seesaa.net/article/456099128.html) (v18 Top Edition):

![Naginata Preset Layout](docs/images/naginata-layout.svg)

For the chord map and full tables of dakuten/handakuten, yōon, small kana,
gairaion (35 direct 3-key combos), and special 2-key combos, see the
[Naginata Preset Cheatsheet](docs/naginata-cheatsheet.md) (Japanese).

## NICOLA Preset Layout (Standard + NICOLA-J/F E-Row)

Full 43-key + dual-thumb layout provided by the built-in NICOLA preset
(`cdis-nicola.dtsi`), based on the
[NICOLA standard specification](http://nicola.sunicom.co.jp/spec/kikaku.htm)
(with the 2018.11 errata) and the NICOLA-J/F JIS proposal E-row:

![NICOLA Preset Layout](docs/images/nicola-layout.svg)

For the complete key tables across rows E/D/C/B/A, romaji-IME notes, and compact
keyboard customization examples, see the
[NICOLA Preset Cheatsheet](docs/nicola-cheatsheet.md) (Japanese).

## Shin-Geta Preset Layout (Thumb-Less Character Chords)

Base layout provided by the built-in Shin-Geta preset (`cdis-shingeta.dtsi`),
based on kouy's [Shin-Geta layout](https://kouy.exblog.jp/13627994/) (with the
2015.06 revision). It requires no thumb-shift keys and maps all six dual-role
shift keys (`D`/`K`, `S`/`L`, `I`/`O`) through character combos:

![Shin-Geta Preset Layout](docs/images/shingeta-layout.svg)

For the yōon and number-row chord map and complete tables of all 43 keys and
109 two-key combos, see the
[Shin-Geta Preset Cheatsheet](docs/shingeta-cheatsheet.md) (Japanese), or
[Getting Started](docs/getting-started.en.md#shin-geta-preset) for setup examples.

## Installation

Add the module to the ZMK config's `west.yml`:

```yaml
manifest:
  remotes:
    - name: matoi
      url-base: https://github.com/matoi
  projects:
    - name: zmk-chord-input-system
      remote: matoi
      revision: v0.4.0
```

Pin a release tag (e.g., `v0.4.0`) or commit SHA for reproducible builds. When
using Host IME Sync, match the minor version between `zmk-chord-input-system`
and [chordis-bridge](https://github.com/matoi/chordis-bridge) (`v0.X.*` tracks
Host Sync protocol `vX`, while patch versions evolve independently). The module
can also be supplied through `ZMK_EXTRA_MODULES`.

## Minimal Setup

Include a preset and place its chord-input layer directly above the default
layer:

```dts
#include <behaviors/cdis-naginata.dtsi>

#define LAYER_BASE 0
#define LAYER_NAGINATA 1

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

In a complete keymap, place `&cdis_src 1` (Japanese) and `&cdis_src 0` (ASCII) on your layers and
add any physical-layout-specific bindings between these block macros. See
[Getting Started](docs/getting-started.en.md) for complete setup guidance and
the NICOLA preset.

## Documentation

- [Chordis Input Specification](docs/chordis-spec.md) (Japanese): sole
  normative behavior specification
- [Host IME Sync Specification](docs/host-ime-sync-spec.md) (Japanese): vendor
  Raw HID protocol and host helper architecture
- [Getting Started](docs/getting-started.en.md): preset setup
- [Naginata Preset Cheatsheet](docs/naginata-cheatsheet.md) (Japanese): full layout diagram and combo tables
- [NICOLA Preset Cheatsheet](docs/nicola-cheatsheet.md) (Japanese): full 43-key NICOLA layout diagram and table
- [Shin-Geta Preset Cheatsheet](docs/shingeta-cheatsheet.md) (Japanese): layout & chord diagrams and full 43-key / 109-combo tables
- [Reference](docs/reference.en.md): behaviors, macros, and properties
- [Design and Architecture](docs/design.md) (Japanese): implementation
  structure and rationale
- [Japanese Getting Started](docs/getting-started.md)
- [Japanese Reference](docs/reference.md)

## External References

- [NICOLA standard specification](http://nicola.sunicom.co.jp/spec/kikaku.htm)
- [Naginata layout](https://oookaworks.seesaa.net/article/456099128.html)
- [Shin-Geta layout](https://kouy.exblog.jp/13627994/)
