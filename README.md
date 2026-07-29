# zmk-chord-input-system

ZMK 上で日本語の同時打鍵・親指シフト入力を行うための module。
共通の入力 engine と、NICOLA・薙刀式のプリセットを提供する。

English version: [README.en.md](README.en.md)

## 主な機能

- NICOLA、薙刀式、独自配列
- 最大 4 種類の shift と、文字キーごとの最大 5 面
- 親指シフトと文字同士の combo
- combo と協調する built-in hold-tap
- shortcut、word、状態を持つ behavior の passthrough
- split / unibody ZMK keyboard

ホスト側の日本語 IME はローマ字入力モードを前提とする。かな漢字変換と、
OS や application が独立に変更した IME 状態の観測は行わない。

動作の正確な定義と NICOLA 原規格との差分は
[Chordis 入力仕様](docs/chordis-spec.md)を参照すること。

## インストール

ZMK config の `west.yml` に module を追加する。

```yaml
manifest:
  remotes:
    - name: matoi
      url-base: https://github.com/matoi
  projects:
    - name: zmk-chord-input-system
      remote: matoi
      revision: "REPLACE_WITH_RELEASE_TAG_OR_COMMIT_SHA"
```

再現可能な build には release tag または commit SHA を指定する。構成に合わせて
`ZMK_EXTRA_MODULES` から追加することもできる。

## 最小構成

プリセットを include し、default layer の直上へ chord-input layer を置く。

```dts
#include <behaviors/cdis-naginata.dtsi>

#define LAYER_BASE 0
#define LAYER_NAGINATA 1

/ {
    keymap {
        compatible = "zmk,keymap";

        naginata_layer {
            bindings = <
                CDIS_NAGINATA_LT  CDIS_NAGINATA_RT
                CDIS_NAGINATA_LM  CDIS_NAGINATA_RM
                CDIS_NAGINATA_LB  CDIS_NAGINATA_RB
                &cdis_on LAYER_NAGINATA
                CDIS_NAGINATA_LH  CDIS_NAGINATA_RH
                &cdis_off LAYER_NAGINATA
            >;
        };
    };
};
```

実際の keymap では通常 layer に `&cdis_on LAYER_NAGINATA` を置き、上の block
macro の間へ実機に必要な binding を配置する。NICOLA を含む導入例は
[Getting Started](docs/getting-started.md)を参照すること。

## ドキュメント

- [Chordis 入力仕様](docs/chordis-spec.md): 唯一の規範的な動作仕様
- [Getting Started](docs/getting-started.md): プリセットの導入
- [Reference](docs/reference.md): behavior、macro、property
- [Design and Architecture](docs/design.md): 実装構造と設計理由
- [English Getting Started](docs/getting-started.en.md)
- [English Reference](docs/reference.en.md)

## 外部資料

- [NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)
- [薙刀式](https://oookaworks.seesaa.net/article/456099128.html)
