# zmk-chord-input-system

ZMK で日本語の同時打鍵や親指シフト入力を実現するためのモジュールです。
共通の入力エンジンに加え、NICOLA・薙刀式・新下駄配列のプリセットを提供します。

英語版: [README.en.md](README.en.md)

## 主な機能

- NICOLA、薙刀式、新下駄配列（親指シフトなし）、独自配列に対応（対応範囲の整理は [設計とアーキテクチャ](docs/design.md#対応配列の射程と境界) を参照）
- 最大 4 種類のシフトと、文字キーごとに最大 5 つの入力面
- 親指シフトと文字キー同士のコンボ（リリース確定／押下即確定を配列ごとに選択可）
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

## 薙刀式プリセット配列（v18 トップ版）

大岡俊彦氏考案の[薙刀式](https://oookaworks.seesaa.net/article/456099128.html)（v18 トップ版）に基づく、付属プリセット（`cdis-naginata.dtsi`）の基本配列です。

![薙刀式プリセット基本配列](docs/images/naginata-layout.svg)

濁音・半濁音（異手同時押し）、拗音、小書き、外来音（全 35 種）、特殊 2 キーコンボの詳しい一覧と同時押しマップは、
[薙刀式プリセット チートシート](docs/naginata-cheatsheet.md)を参照してください。

## NICOLA プリセット配列（標準配列＋NICOLA-J／F 型 E 段）

[NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)（2018年11月正誤表反映）および JIS 規格提案（NICOLA-J／F 型）に基づく、付属プリセット（`cdis-nicola.dtsi`）の全 43 文字キー＋左右親指配列です。

![NICOLA プリセット配列](docs/images/nicola-layout.svg)

E・D・C・B・A 段の全キー表、ローマ字 IME 上の制約、小型キーボード向けの抜粋配置・カスタマイズ例は、
[NICOLA プリセット チートシート](docs/nicola-cheatsheet.md)を参照してください。

## 新下駄配列プリセット（親指シフトなし・文字同時打鍵）

kouy 氏考案の[新下駄配列](https://kouy.exblog.jp/13627994/)（2015年6月改定反映）に基づく、付属プリセット（`cdis-shingeta.dtsi`）の基本配列です。親指キーを一切消費せず、左右中指（`D`/`K`）・薬指（`S`/`L`）・上段拗音（`I`/`O`）の 6 シフト面を文字コンボで実現します。

![新下駄配列プリセット基本配列](docs/images/shingeta-layout.svg)

拗音シフト（`I`/`O`）・最上段数字シフト（小書き・みゃ/びゃ/ぴゃ・記号）の同時押しマップと全 43 キー・109 コンボの一覧は、
[新下駄配列プリセット チートシート](docs/shingeta-cheatsheet.md)を参照してください（導入例は [導入ガイド](docs/getting-started.md#新下駄配列プリセット)）。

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
      revision: v0.4.0
```

再現性のあるビルドにするには、リリースタグ（例: `v0.4.0`）またはコミット SHA を指定してください。
Host IME 同期を使う場合、`zmk-chord-input-system` と [chordis-bridge](https://github.com/matoi/chordis-bridge) はマイナーバージョン（`v0.X.*` ↔ プロトコル `vX`）を揃えて使用します（パッチバージョンは各リポジトリ独立で更新されます）。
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
- [薙刀式プリセット チートシート](docs/naginata-cheatsheet.md): 単打・シフト・濁音・拗音・小書き・外来音・特殊コンボ一覧
- [NICOLA プリセット チートシート](docs/nicola-cheatsheet.md): E・D・C・B 段の全 43 キー配列図と一覧
- [新下駄配列プリセット チートシート](docs/shingeta-cheatsheet.md): 単打・中指／薬指・拗音・最上段シフトの配列図と全 109 コンボ一覧
- [リファレンス](docs/reference.md): behavior、マクロ、プロパティの一覧
- [設計とアーキテクチャ](docs/design.md): 実装の構造と設計上の判断
- [英語版の導入ガイド](docs/getting-started.en.md)
- [英語版リファレンス](docs/reference.en.md)

## 外部資料

- [NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)
- [薙刀式](https://oookaworks.seesaa.net/article/456099128.html)
- [新下駄配列](https://kouy.exblog.jp/13627994/)
