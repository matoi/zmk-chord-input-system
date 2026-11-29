# zmk-chord-input-system

ZMK で日本語の同時打鍵や親指シフト入力を実現するためのモジュールです。
共通の入力エンジンに加え、NICOLA と薙刀式のプリセットを提供します。

英語版: [README.en.md](README.en.md)

## 主な機能

- NICOLA、薙刀式、独自配列に対応
- 最大 4 種類のシフトと、文字キーごとに最大 5 つの入力面
- 親指シフトと文字キー同士のコンボ
- コンボと連携する組み込みの hold-tap
- ショートカット、Passthrough Word、状態を持つ behavior のパススルー
- 分割型・一体型の ZMK キーボードに対応
- オプトインのホスト OS IME 自動同期（ベンダー Raw HID / USB・BLE 両対応、[chordis-bridge](https://github.com/matoi/chordis-bridge) と連携）

利用するには、ホスト側の日本語 IME をローマ字入力モードに設定してください。
かな漢字変換は IME に委ねており、Chordis 自体は変換を行いません。標準の HID 経路だけでは
OS やアプリケーション側の IME 変化を検出できませんが、オプトインのホスト IME 同期
（`chordis-host-sync-hid` snippet ＋ `chordis-bridge`）を有効にすると、Chord Input layer・
`auto-off-keys`・IME 状態イベントをホスト OS の IME に自動追従させられます（ヘルパー未導入
端末ではそのまま手動切替で動作します）。

詳しい動作と NICOLA 原規格との相違点については、
[Chordis 入力仕様](docs/chordis-spec.md)を参照してください。

## インストール

ZMK の設定リポジトリにある `west.yml` へ、次のようにモジュールを追加します。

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

再現性のあるビルドにするには、リリースタグまたはコミット SHA を指定してください。
環境に応じて、`ZMK_EXTRA_MODULES` 経由でモジュールを追加することもできます。

## 最小構成

プリセットをインクルードし、default layer のすぐ上に chord-input layer を
配置します。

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

実際の keymap では、通常使用する layer に `&cdis_src 1`（日本語）や `&cdis_src 0`（英数）を置きます。
また、上記のブロックマクロの間には、実機のレイアウトに合わせて必要な binding を
追加してください。NICOLA プリセットを含む詳しい導入例は、
[導入ガイド](docs/getting-started.md)を参照してください。

## ドキュメント

- [Chordis 入力仕様](docs/chordis-spec.md): 動作を定める唯一の規範仕様
- [ホスト IME 同期 設計仕様書](docs/host-ime-sync-spec.md): ベンダー Raw HID プロトコルとホスト連携仕様
- [導入ガイド](docs/getting-started.md): プリセットの導入方法
- [リファレンス](docs/reference.md): behavior、マクロ、プロパティの一覧
- [設計とアーキテクチャ](docs/design.md): 実装の構造と設計上の判断
- [英語版の導入ガイド](docs/getting-started.en.md)
- [英語版リファレンス](docs/reference.en.md)

## 外部資料

- [NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)
- [薙刀式](https://oookaworks.seesaa.net/article/456099128.html)
