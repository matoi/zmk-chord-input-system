# Getting Started

プレーンな ZMK keymap overlay から chordis のプリセットを使い始めるためのガイド。
動作仕様は [Chordis 入力仕様](chordis-spec.md)、全設定項目は
[Reference](reference.md)を参照すること。

English version: [getting-started.en.md](getting-started.en.md)

## 事前準備

1. この module を ZMK build の `west.yml` または `ZMK_EXTRA_MODULES` に追加する。
2. OS 側の日本語 IME をローマ字入力にする。
3. default layer の直上を chord-input layer にする。

```c
#define LAYER_BASE 0
#define LAYER_CDIS 1
#define LAYER_NUM 2
#define LAYER_FN 3
```

上位の一時 layer より chord-input layer を下に置く必要がある。詳細な制約は
[Chordis 入力仕様](chordis-spec.md)の「3.1 配列の一般則」および「7. LayerとIME」を参照すること。

## 薙刀式プリセット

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
                /* 実機の通常 bindings */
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

`CDIS_NAGINATA_*` は 5 キーずつの左右ブロックと親指 binding を展開する layout
macro。実機の物理 layout に合わせてブロックの間へ追加 binding を置くか、
個々の `&cdis_ng_*` binding を直接配置する。

この preset は薙刀式（v18 トップ版）の文字 behavior、center-shift thumb、
拗音・濁音・半濁音・小書き・外来音・特殊 2 キーコンボ（`V+M`→`RET`、
`F+G`→`&cdis_src 0`、`H+J`→`&cdis_src 1`）を含む。一部の文字面には cursor や
backspace も含まれる。配列図と全コンボの一覧は
[薙刀式プリセット チートシート](naginata-cheatsheet.md)を参照すること。

## NICOLA プリセット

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
                /* 実機の通常 bindings */
                &cdis_src 1
            >;
        };

        nicola_layer {
            bindings = <
                /* 12 列＋数字段付きキーボードでの配置例（不足列は &trans で補完） */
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

`CDIS_NICOLA_*` は NICOLA 規格（2018年11月正誤表反映の D・C・B 段 32 キー＋
NICOLA-J／F 型 E 段 11 キー、計 43 文字キー＋左右親指）のブロックを展開する。
各マクロの展開キー数は `LN`/`RN` が **5 + 6**、`LT`/`RT` が **5 + 7**
（`D11` 読点・`D12` 濁点を含む）、`LM`/`RM` と `LB`/`RB` が各 **5 + 5** である。
片側 5×3 などの小型分割キーボードでは、E 段や `D11`/`D12` を省略して個々の
`&cdis_nc_*` を直接配置する。全キーの配列図と一覧は
[NICOLA プリセット チートシート](nicola-cheatsheet.md)、プリセットの判定規則が
NICOLA 原規格と異なる箇所は [Chordis 入力仕様](chordis-spec.md) を参照すること。

## 新下駄配列プリセット

```dts
#include <behaviors/cdis-shingeta.dtsi>

#define LAYER_BASE 0
#define LAYER_SHINGETA 1

&cdis_layout_shingeta {
    layers = <LAYER_SHINGETA>;
    /* 2 キー目押下時に即出力したい場合は有効化 */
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
                /* 実機の通常 bindings */
                &cdis_src 1
            >;
        };

        shingeta_layer {
            bindings = <
                /* 11 列＋数字段付きキーボードでの配置例（親指キーは自由に配置可能） */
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

`CDIS_SHINGETA_*` は新下駄配列（主要 3 段 32 キー＋最上段 11 キー、計 43 キー）を展開する。
各マクロの展開キー数は `LN`/`RN`・`LT`/`RT`・`LM`/`RM` が各 **5 + 6**、`LB`/`RB` が **5 + 5** であり、
親指シフトキーは使用しない。数字段を持たないキーボードでは `LN`/`RN` を省略し、
必要に応じて `&cdis_combos_shingeta_numrow` を `combo-sets` から外して代替の小書きコンボ等を
追加できる。全キーの配列図と 109 コンボの一覧は
[新下駄配列プリセット チートシート](shingeta-cheatsheet.md) を参照すること。

## よく使う追加設定

### 文字キーへ hold を追加

```dts
&cdis_nc_si {
    hold-behavior = <&kp>;
    hold-param = <LSHFT>;
    tapping-term-ms = <220>;
    quick-tap-ms = <150>;
};
```

chord-input の文字を ZMK の通常の `&mt` で包まず、built-in hold-tap を設定する。

### Modifier を配置

```dts
#include <zmk-chordis/helpers.h>

ZMK_NC_PASSTHROUGH(cdis_lctrl, bindings = <&kp LCTRL>;)
```

chord-input layer には `&kp LCTRL` ではなく、生成された `&cdis_lctrl` を置く。

### Auto-Off

```dts
&cdis_config {
    auto-off-keys = <
        (MOD_LCTL|MOD_RCTL) X
        (MOD_LCTL|MOD_RCTL) S
    >;
};
```

### Passthrough Word

プリセットが提供する `&cdis_pt_word` を任意の keymap position に置く。継続キーを
変更する場合:

```dts
&cdis_pt_word {
    continue-list = <UNDERSCORE BACKSPACE DELETE MINUS SPACE>;
};
```

### BLE / Split 構成での推奨 Kconfig（任意）

ローマ字出力は 1 仮名につき複数文字（press + release で 2〜10 HID レポート）を連続送出するため、
BLE 接続での高速同時打鍵やトラックボール・`chordis-host-sync-hid` との併用時は、
キーボード（Split 構成では central 側）の `.conf` ファイルへ ZMK 標準の Kconfig を追記しておくと
レポート欠落を防ぎやすくなる（ZMK 本体のソース変更は不要）：

```kconfig
# BLE キーボード HID レポートキューを拡張（既定 20 → 40）
CONFIG_ZMK_BLE_KEYBOARD_REPORT_QUEUE_SIZE=40
# BLE L2CAP 送信バッファを増設（Split / ポインティング / Host Sync 併用時の競合緩和）
CONFIG_BT_L2CAP_TX_BUF_COUNT=8
# Split BLE の子機→親機キーイベント受信キューを拡張（Split central のみ、既定 5 → 10）
CONFIG_ZMK_SPLIT_BLE_CENTRAL_POSITION_QUEUE_SIZE=10
```

これらの正確な動作と追加 property は [Reference](reference.md)から
[Chordis 入力仕様](chordis-spec.md)をたどること。

## 最初の確認

1. `&cdis_src 1` で対象 layer と IME が有効になる。
2. 文字単独、左右 thumb との同時打鍵、thumb 単独 tap を確認する。
3. `&cdis_src 0` で layer と IME が無効（英数）になる。
4. 利用する場合は文字コンボ、built-in hold-tap、passthrough を順に確認する。

IME を OS やアプリから独立に切り替えると firmware の layer と同期しない。
`&cdis_src 1` / `&cdis_src 0` を chord-input layer 内にも残すと手動で復旧できる。

## 次に読むもの

- [Chordis 入力仕様](chordis-spec.md): 入力判定、出力順序、NICOLA との差分
- [Reference](reference.md): customization と全設定項目
- [Design and Architecture](design.md): 実装構造
