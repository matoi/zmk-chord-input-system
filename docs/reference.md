# Reference

この文書は chordis の公開 behavior、macro、Devicetree property を設定するための
リファレンスである。入力判定や出力順序の規範は
[Chordis 入力仕様](chordis-spec.md)を参照すること。

English version: [reference.en.md](reference.en.md)

## プリセット

```dts
#include <behaviors/cdis-naginata.dtsi>
#include <behaviors/cdis-nicola.dtsi>
#include <behaviors/cdis-shingeta.dtsi>

&cdis_layout_naginata { layers = <LAYER_NAGINATA>; };
&cdis_layout_nicola   { layers = <LAYER_NICOLA>; };
&cdis_layout_shingeta { layers = <LAYER_SHINGETA>; };
```

全プリセットは共通の `cdis-common.dtsi`（include guard 付き）を読み込むため、
同じ keymap で同時に `#include` して複数配列レイヤーを共存させられる。

薙刀式プリセットは文字 behavior（`&cdis_ng_*`）、センターシフト親指 behavior
（`&cdis_ng_thumb_l` / `&cdis_ng_thumb_r`）、配列設定 `cdis_layout_naginata`、および
拗音・濁音・半濁音・小書き・外来音・特殊 2 キーコンボの各 `zmk,chord-input-combo-set`
を含む。NICOLA プリセットは標準配列の全 43 文字 behavior（D・C・B 段の 32 キー＋
NICOLA-J／F 型 E 段の 11 キー、`&cdis_nc_*`）、左右の親指 behavior
（`&cdis_nc_thumb_l` / `&cdis_nc_thumb_r`）、および配列設定 `cdis_layout_nicola`
（`thumb-shift-mode = "oneshot"`、コンボ無効）を含む。新下駄配列プリセットは親指シフトを
使わない代表配列として全 43 キー（主要 3 段 32 キーうち `:`/`'`=`&cdis_sg_bspc`＋最上段 11 キー、`&cdis_sg_*`）、配列設定 `cdis_layout_shingeta`（`default-combo-match-mode = "unshifted-only"`、`timeout-ms = <1>`、`combo-max-gap-ms = <80>`）、および中指・薬指・拗音・最上段の 4 つの `zmk,chord-input-combo-set`（計 109 コンボ）を含む。

各プリセットの layout macro と最小 keymap は
[Getting Started](getting-started.md)を参照すること。
各プリセットの配列図と全キー一覧は
[薙刀式プリセット チートシート](naginata-cheatsheet.md)・
[NICOLA プリセット チートシート](nicola-cheatsheet.md)・
[新下駄配列プリセット チートシート](shingeta-cheatsheet.md)を参照すること。

## 基本 Behavior

| binding | 用途 | parameter |
| --- | --- | --- |
| `&cdis_src` | 指定した入力ソース（layer と OS 切替キー）へ切り替える | `source-id` |
| `&cdis_layer` | 現在接続先のソースレイヤー有効／無効（通常配列モード）を切り替える | `CDIS_LAYER_TOGGLE` / `ENABLE` / `DISABLE` |
| `&cdis_nc_thumb_l` / `r` | NICOLA 左／右親指シフト（`shift 0` / `shift 1`） | tap binding の parameter |
| `&cdis_ng_thumb_l` / `r` | 薙刀式 センターシフト親指（左右とも `shift 0`） | tap binding の parameter |
| `&cdis_pt_word` | 一時的な ASCII passthrough（`cdis-common.dtsi` が定義） | なし |
| `&cdis_pt_hold` | 押下中のみの default layer passthrough（IME 非切替、`cdis-common.dtsi` が定義） | なし |
| `&cdis_nc_*` / `&cdis_ng_*` / `&cdis_sg_*` | プリセットまたは macro で定義した文字（`&cdis_sg_bspc` は passthrough wrapper） | なし |

chord-input layer の配置条件と各 behavior の正確な動作は
[Chordis 入力仕様](chordis-spec.md)に定める。

公開する Devicetree compatible:

| compatible | binding cells | 用途 |
| --- | ---: | --- |
| `zmk,behavior-chord-input` | 0 | 文字 |
| `zmk,behavior-chord-input-kana` | 1 | kana ID の直接出力 |
| `zmk,behavior-chord-input-thumb` | 1 | シフトと単独 tap |
| `zmk,behavior-chord-input-source` | 1 | 入力ソース切替（`&cdis_src <source-id>`） |
| `zmk,behavior-chord-input-layer` | 1 | ソースレイヤー有効／無効切替（`&cdis_layer <mode>`） |
| `zmk,behavior-chord-input-passthrough` | 0 | 外部 binding wrapper |
| `zmk,behavior-chord-input-passthrough-hold` | 0 | 押下中のみの default layer passthrough |
| `zmk,behavior-chord-input-passthrough-word` | 0 | 一時的 ASCII mode |
| `zmk,chord-input-config` | なし | global config（共通機能および既定値） |
| `zmk,chord-input-layout` | なし | 配列／レイヤー単位の設定（`layers` / `combo-sets` / タイミング・hold-tap 上書き） |
| `zmk,chord-input-combo-set` | なし | 名前付き文字コンボ集合（`child-binding` で各コンボを定義） |
| `zmk,chord-input-profile` | なし | 接続先別プロファイル（`endpoints` / `suppress-layer-default`＋子ソース群） |
| `zmk,chord-input-source` | なし | 入力ソース定義（`source-id` / `layer` / `keycode`） |

## 文字 Behavior

### 再配置

配列だけを変える場合は、定義を変更せず keymap の `bindings` を並べ替える。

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

### 文字面の上書き

プリセット include 後に既存 node の `keys` を上書きできる。

```dts
#include <behaviors/cdis-nicola.dtsi>

&cdis_nc_ka {
    keys = <KANA_KA KANA_E KANA_GI>;
};
```

`keys` は `<unshifted shift0 shift1 [shift2] [shift3]>` の 3–5 要素で、かな ID・コンボ用
マーカー ID・`KANA_NONE`・`CDIS_KEY()` 生 keycode を指定できる。
定数は `<zmk-chordis/keys.h>` に定義される。

### 新規定義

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

生成される binding は `&cdis_my_wa`、`&cdis_my_ka`、`&cdis_my_ta`。

### 生の keycode

かな面から ZMK keycode を出す値は `CDIS_KEY()` で encode する。

```dts
CHORD_INPUT_BEHAVIOR5(
    my_bspc,
    CDIS_KEY(BSPC), KANA_SA, KANA_NONE, KANA_NONE, KANA_NONE
)
```

## 親指 Behavior

プリセットの親指 behavior は tap 時に `&kp` を呼び、keymap の parameter を渡す。
プリセット間の衝突を避けるため、NICOLA は `&cdis_nc_thumb_l` / `&cdis_nc_thumb_r`、
薙刀式は `&cdis_ng_thumb_l` / `&cdis_ng_thumb_r` として独立定義されている。

```dts
/* NICOLA */
&cdis_nc_thumb_l SPACE
&cdis_nc_thumb_r SPACE

/* 薙刀式 */
&cdis_ng_thumb_l SPACE
&cdis_ng_thumb_r SPACE
```

tap behavior は node の `bindings` で個別に置き換えられる。

```dts
&cdis_nc_thumb_r {
    bindings = <&mkp>;
};
```

親指 node の `side` は `"left"`、`"right"`、`"shift2"`、`"shift3"` のいずれか。
`bindings` は単独 tap で invoke する behavior を指定する。なお、薙刀式プリセットでは
左右どちらの親指もセンターシフト（`shift 0`）として機能させるため、`&cdis_ng_thumb_l`・
`&cdis_ng_thumb_r` ともに `side = "left"` に設定されている。

## Built-In Hold-Tap

既存文字へ hold を追加する例:

```dts
&cdis_nc_si {
    hold-behavior = <&kp>;
    hold-param = <LSHFT>;
    tapping-term-ms = <220>;
    quick-tap-ms = <150>;
};
```

別 node として定義する例:

```dts
CHORD_INPUT_BEHAVIOR_HT(si_lshft, KANA_SI, KANA_A, KANA_ZI, &kp, LSHFT)
```

利用できる helper は `CHORD_INPUT_BEHAVIOR_HT`、`CHORD_INPUT_BEHAVIOR_HT_T`、
`CHORD_INPUT_BEHAVIOR4_HT`、`CHORD_INPUT_BEHAVIOR4_HT_T`、
`CHORD_INPUT_BEHAVIOR5_HT`、`CHORD_INPUT_BEHAVIOR5_HT_T`。

文字 node の hold-tap property:

| property | 既定 | 用途 |
| --- | ---: | --- |
| `hold-behavior` | なし | hold 時に invoke する behavior |
| `hold-param` | なし | hold behavior へ渡す parameter |
| `flavor` | `"inherit"` | `"inherit"` / `"balanced"` / `"tap-preferred"`。`"inherit"` はアクティブ配列または global の `default-hold-tap-flavor`（既定 `"balanced"`）を継承 |
| `tapping-term-ms` | `0` | per-key 値。`0` は配列／global 値を継承 |
| `quick-tap-ms` | `0` | per-key 値（press 時刻基準・直前同一 position）。`0` は配列／global 値を継承、`1` で個別無効化 |
| `require-prior-idle-ms` | `0` | per-key 値（press 時刻基準）。`0` は配列／global 値を継承、`1` で個別無効化 |
| `hold-after-partner-release-ms` | `0` | コンボ／親指競合相手の解放後猶予（ms）。`0` は配列／global 値を継承、`1` で実質最小化 |
| `hold-trigger-key-positions` | 空 | ZMK 標準互換の positional hold-tap 許可 position 一覧 |
| `hold-trigger-on-release` | `false` | positional 判定を他キー解放時まで遅らせる（実効値は `per-key \|\| layout \|\| global`） |

各値の判定への作用、継承規則、境界条件は
[Chordis 入力仕様](chordis-spec.md)を参照すること。

## Passthrough

### 明示的 Behavior

Chord Input layer 上で直接または `&trans` 経由で配置した非 Chordis キー（`&kp ENTER`、
`&lt`、`&mt`、`&mo` 等）は、保留中のかながある状態で押下されたときにイベントリスナーが
自動で flush する。そのため、default layer と同じ位置の外部キーを使うだけなら
`&trans` のままでよい。

Chord Input layer 側に default layer と異なる modifier / layer behavior を配置し、
passthrough 時に default layer の同位置 binding へ分岐させたい場合は
`ZMK_NC_PASSTHROUGH` で包む。

```dts
#include <zmk-chordis/helpers.h>

ZMK_NC_PASSTHROUGH(cdis_lctrl, bindings = <&kp LCTRL>;)
```

keymap では `&cdis_lctrl` を配置する。
生成 node の `bindings` が、passthrough していないときに invoke する内側の
binding である。

なお、いずれかの modifier や passthrough 状態が有効になると、他の
`ZMK_NC_PASSTHROUGH` キーも default layer の同位置 binding へ分岐する。そのため、
Chord Input layer 側の独自配置同士で modifier を重ね押し（modifier stacking）する
用途には対応しない（default layer の同位置に同じ modifier が配置されていれば
重ね押しとして機能する）。

### Passthrough Word

```dts
&cdis_pt_word {
    continue-list = <UNDERSCORE BACKSPACE DELETE MINUS SPACE>;
    ime-keycode = <LANG2>;
    ime-restore-keycode = <LANG1>;
    strict-modifiers;
};
```

| property | 用途 |
| --- | --- |
| `continue-list` | mode を継続する追加 keycode |
| `ime-keycode` | activation 時の IME key。省略時は `source-id = 0` の `keycode`（未登録なら `LANG2`）、`0` で無効 |
| `ime-restore-keycode` | deactivation 時の IME key。省略時は起動前ソースの `keycode`（未登録なら `LANG1`）、`0` で無効 |
| `strict-modifiers` | modifier 中は英数キーも `continue-list` で判定 |

### Passthrough Hold（`&cdis_pt_hold`）

押下している間だけ default layer の同位置 binding へ透過させる behavior。IME 切替や
レイヤー切替を行わずにマウスキーや default layer 固有の binding を使いたい場合に
配置する（両プリセットが `&cdis_pt_hold` を定義）。

```dts
/* Chord Input layer の親指位置などに配置 */
&cdis_pt_hold
```

### 状態を持つ Behavior

```dts
#include <zmk-chordis/helpers.h>

ZMK_CDIS_BOUNDARY(cdis_caps_word, bindings = <&caps_word>;)

&cdis_config {
    passthrough-behaviors = <&caps_word &shift_word>;
};
```

参照先は device data の先頭が `bool active` である provider ABI を満たす必要がある。
外部 behavior の ABI と pre-activation commit の要件、および明示的 C API は
[Chordis 入力仕様](chordis-spec.md)を参照すること。

Chord Input layer から `&caps_word` や `&shift_word` を起動・トグルする場合は、直接
配置せず `ZMK_CDIS_BOUNDARY`（`boundary-only;` を有効にした
`zmk,behavior-chord-input-passthrough`）で包んだ binding（例: `&cdis_caps_word`）を
配置する。`boundary-only` wrapper は provider が active の間も default layer へ分岐
せず、常に保留中のかなを commit してから内側の binding を invoke する。

## Global Config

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
    /* 省略時は source-id = 0 の keycode（未登録なら LANG2）、0 で非送信 */
    auto-off-ime-keycode = <LANG2>;
};
```

| property | DTS default | 有効範囲 |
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

`auto-off-keys` は `(modifier mask, encoded keycode)` の組を並べる。
`auto-off-ime-keycode` は `auto-off-keys` 完了時に送る IME 英数 keycode で、
省略時は `source-id = 0` の `keycode`（未登録なら `LANG2`）、`0` で送信を無効にする。
`sequential-ratio-threshold`はms値ではなく、親指シフトの逐次判定でoverlap時間へ掛ける
無次元の倍率である。
`thumb-shift-mode` は親指先行時のシフト方式を選択する。`"oneshot"`（NICOLA プリセット既定）は NICOLA 準拠の 1 文字使い切り・S5 保留・親指→文字→親指の再配分（処理 B）・親指先行の逐次判定（処理 D）を行い、`"continuous"`（薙刀式プリセットおよび DTS 省略時既定）は SandS 型の連続シフト・即時出力を行う。
文字コンボ用のロールオーバー抑止パラメータは次の通り：
- `combo-max-gap-ms`: 2キーの押下差の上限（ms）。`0` のときは `combo-timeout-ms` を使う。
- `combo-sequential-min-overlap-ms` / `combo-sequential-ratio-threshold`: 交差解放（`key1 ON → key2 ON → key1 OFF`）時に `overlap < min-overlap` または `押下差 > overlap × ratio` ならロールオーバー（逐次打鍵）として `key1` を単独確定し `key2` を残す。既定の `ratio = 1` は薙刀式相当（`overlap >= 押下差` で同時打鍵）、`0` で各判定を無効化。入れ子解放（`key2` を先に離す）は常にコンボ成立。
- `combo-commit-mode`: 2 キー直接コンボの確定タイミング。`"on-release"`（既定）は解放／3 キー目／タイムアウトまで保留し交差ロールオーバー判定を有効化する。`"on-press"` は両キーが未確定 hold-tap でなく 3 キーコンボ（直接 3 キー／2 段 chain）へ発展し得ない場合に限り 2 キー目押下時点で即座に出力・解放する（ロールオーバー抑止は `combo-max-gap-ms` で行う）。
property 間の意味的な関係は [Chordis 入力仕様](chordis-spec.md)を参照すること。

## 配列設定（`zmk,chord-input-layout`）とコンボセット（`zmk,chord-input-combo-set`）

### 配列設定（`zmk,chord-input-layout`）

複数の同時打鍵配列レイヤー（例: NICOLA と薙刀式）を同一キーマップ上で共存させるため、
各レイヤーの入力規則と有効なコンボ集合を `zmk,chord-input-layout` ノード（最大 8 件）で
定義する。

```dts
#include <behaviors/cdis-nicola.dtsi>
#include <behaviors/cdis-naginata.dtsi>

&cdis_layout_nicola {
    layers = <LAYER_NICOLA>;
    timeout-ms = <90>;
    /* NICOLA に拗音コンボだけ共有したい場合は以下を追加 */
    /* combo-sets = <&cdis_combos_youon>; */
};

&cdis_layout_naginata {
    layers = <LAYER_NAGINATA>;
    combo-max-gap-ms = <80>;
};
```

| property | 必須 / 既定 | 用途 |
| --- | --- | --- |
| `layers` | **必須** | この配列設定を適用する ZMK レイヤー番号配列（`> 0`、レイヤー数未満、複数 layout 間の重複はビルドエラー） |
| `combo-sets` | 任意（省略時はコンボ無効） | この配列で有効化する `zmk,chord-input-combo-set` ノード群（phandles、**先勝ち優先**）。複数 layout で同一セットを共有しつつ、先頭に上書き用セットを並べて一部変更・打ち消し可能 |
| 上記グローバル表の全タイミング／親指シフト／コンボ／hold-tap 項目 | 任意（省略時は `cdis_config` を継承） | 配列固有の上書き値。`default-hold-trigger-on-release` は `per-key \|\| layout \|\| global` の OR 合成 |

### 文字コンボ（`zmk,chord-input-combo-set`）

文字コンボはすべて `zmk,chord-input-combo-set` ノード（最大 32 件）の子ノードとして登録する
（ZMK 標準 `zmk,combos` と同じ `child-binding` 形式）。順序を入れ替えた定義は不要。
`keys` に 2 要素を指定すると 2 キーコンボ、3 要素を指定すると 2 キー中間出力を持たない
直接 3 キーコンボになる（要素数は 2 または 3 のみ許可）。出力先には `result`（かな ID
または `CDIS_KEY()`）または `bindings`（単一の ZMK behavior binding。成立時に tap 実行）
のいずれか一方を指定する。

```dts
/ {
    my_custom_combos: my_custom_combos {
        compatible = "zmk,chord-input-combo-set";

        my_combo_syo: my_combo_syo {
            keys = <KANA_SI KANA_YO>;
            result = <KANA_SYO>;
            /* 省略時はアクティブ配列（または cdis_config）の default-combo-match-mode を継承 */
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

`match-mode` には `"any-face"`（全 5 面）、`"unshifted-only"`（非シフト時の
`keys[0]` 同士のみ）、`"active-face-only"`（非シフト時は `keys[0]` 同士、シフト時は
現在シフト面同士のみ）、`"shifted-only"`（シフト中のみ）を指定できる。

プリセットの特定コンボを全配列まとめて無効化したい場合は、include 後に
`status = "disabled";` を設定する（例: `&cdis_combo_ng_eisu { status = "disabled"; };`）。
プリセットの既存セットへコンボを 1 件追加したい場合は
`&cdis_combos_naginata_special { my_combo { ... }; };` のように再オープンできる。

共有セットを複数配列で使い回しつつ **片方の配列だけ一部コンボを上書き／打ち消し** したい
場合は、専用の上書き用 `zmk,chord-input-combo-set` を作成して対象配列の `combo-sets` の
先頭に配置する（記述順の先勝ち）。打ち消し（無効化）は `result = <KANA_NONE>;` で指定する
（2 キー・直接 3 キーの両方に対応し、打ち消されたペアのキーは `is_combo_candidate` からも
除外される）。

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

#### ZMK 標準コンボ（`zmk,combos`）との優先順位と併用上の注意

ZMK 標準コンボは `layers` を省略すると全レイヤーで有効になり、イベント配送経路上で
`keymap`（Chordis behavior）より前段で処理される（未確定の Chordis 内蔵 hold-tap が
ない限りイベントはそのまま ZMK `combo` へ届く）。

- **衝突時は ZMK 標準コンボが常に優先される**: 同一ペアや 3 キー文字コンボの部分集合
  （例: ZMK 標準の 2 キー `A+B` と Chordis の 3 キー `A+B+C`）が重なると、ZMK 側の
  `timeout-ms` 内では ZMK 標準コンボがイベントを消費し、Chordis 側へ届かない（ZMK 側の
  `timeout-ms` 超過後のみ Chordis コンボが成立するなど打鍵速度で挙動が割れる原因にもなる）。
- **文字キー位置の ZMK 標準コンボは自動 flush の対象外**: 外部キー自動 flush（仕様 §9）は
  押下位置の実効 binding が外部キーかどうかで判定するため、Chordis 文字キー同士に定義した
  ZMK 標準コンボが `&kp ENTER` や `&kp BSPC` 等を発火しても直前の保留かなを自動確定しない
  （`&cdis_src` 等のように behavior 自身が flush するものを除く）。
- **推奨対処**: chord-input layer で不要な ZMK 標準コンボには `layers = <...>;` を明示して
  chord-input layer を除外する。chord-input layer 上でも文字キー同時押しで同じ操作を行いたい
  場合は、`zmk,chord-input-combo-set` 側へ `result = <CDIS_KEY(...)>;` または
  `bindings = <&...>;` として定義する。ZMK 標準コンボを chord-input layer と共用する場合は、
  配列の `combo-sets` と重ならないキー位置へ限定する。

## Kconfig

| symbol | default | range | 用途 |
| --- | ---: | ---: | --- |
| `CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS` | 512 | 1–1024 | 登録できる文字コンボ数の上限（ビルド時検証） |
| `CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS` | 16 | 1–64 | `bindings` を使う文字コンボ数 |
| `CONFIG_ZMK_CHORDIS_MAX_TRACKERS` | 10 | 2–32 | tracker table ごとの要素数 |
| `CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS` | 8 | 4–32 | 未確定 hold-tap 中に捕捉するイベント上限 |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC` | `n` | `y`/`n` | ベンダー HID によるホスト IME 同期を有効化（central のみ） |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE` | `"HID_1"` | 文字列 | ホスト IME 同期が使用する USB HID デバイス名（`CONFIG_ZMK_USB=y` 時） |
| `CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS` | 500 | 100–5000 | オンデマンド生存確認（`EVT(SYNC_REQ)`）の未到達タイムアウト（ms） |
| `CONFIG_ZMK_CHORDIS_TIMING_TRACE` | `y` | `y`/`n` | Vendor HID 経由の焼き直し不要な打鍵タイミング計測（`CMD_TRACE_CTL`/`RSP_TRACE`）を有効化（`ZMK_CHORDIS_HOST_SYNC` 依存・低優先度ワークキュー送信） |
| `CONFIG_ZMK_CHORDIS_TIMING_TRACE_QUEUE_SIZE` | 16 | 4–64 | `RSP_TRACE` 送信キュー容量（満杯時は入力をブロックせず超過トレースのみ破棄） |

文字コンボ 1 件は Flash（RODATA）上に 20 bytes を使用し、検索用ビットマップ群（3 bits/件）はファームウェアビルド時に実際に有効化された DT コンボ件数に合わせて静的確保されるため、未使用の上限枠に対する Flash / RAM の消費はない。
tracker 上限は論理文字、物理文字、物理親指の各 table に独立して適用される。

### 関連する ZMK 側の Kconfig（BLE / Split 構成での推奨値）

以下はいずれも ZMK / Zephyr 標準の Kconfig シンボルであり、ZMK ソースを変更せずキーボード（Split 構成では central 側）の `.conf` で調整できる。BLE 接続時のローマ字バースト出力やポインティングデバイス・ホスト同期併用時のレポート欠落防止に有効（背景と制約は [Design and Architecture](design.md) を参照）：

| symbol | ZMK 既定値 | 推奨目安 | 用途 |
| --- | ---: | ---: | --- |
| `CONFIG_ZMK_BLE_KEYBOARD_REPORT_QUEUE_SIZE` | 20 | 40 | BLE キーボード HID レポート送信キュー長（複数仮名の同時フラッシュ吸収） |
| `CONFIG_BT_L2CAP_TX_BUF_COUNT` | 5（Split Central） | 8 | BLE L2CAP 送信バッファ数（ポインティング・ホスト同期との帯域競合緩和） |
| `CONFIG_ZMK_SPLIT_BLE_CENTRAL_POSITION_QUEUE_SIZE` | 5 | 10 | Split BLE 子機からのキーイベント受信キュー長（Split central のみ） |

## 入力ソース定義（`zmk,chord-input-source`）と接続先プロファイル（`zmk,chord-input-profile`）

`&cdis_src <source-id>`、`&cdis_layer <mode>`、およびホスト入力ソース同期は、名前付きの
`zmk,chord-input-source` ノード定義を共通に参照する（プロファイルごとに最大 16 件）。

単一のソース定義を全接続先で共有する場合は従来どおりトップレベルへ配置する。接続先
（`CDIS_EP_USB` / `CDIS_EP_BLE(n)`、`n = 0..15`）ごとに keycode やレイヤー・既定抑止状態を
分けたい場合は、`zmk,chord-input-profile` ノード（最大 8 件）の子ノードとして配置する。

```dts
#include <zmk-chordis/keys.h> /* CDIS_EP_USB / CDIS_EP_BLE(n) / CDIS_LAYER_* / CDIS_PROF_* */

/ {
    /* USB と BLE#0 は既定で macOS 用プロファイル */
    cdis_profile_mac: cdis_profile_mac {
        compatible = "zmk,chord-input-profile";
        profile-id = <0>;
        label = "Mac Naginata";
        endpoints = <CDIS_EP_USB CDIS_EP_BLE(0)>;

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <LANG2>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <LANG1>; };
    };

    /* BLE#1 は既定で Windows 用プロファイル（USB からも &cdis_prof 1 や bridge で切替可能） */
    cdis_profile_win: cdis_profile_win {
        compatible = "zmk,chord-input-profile";
        profile-id = <1>;
        label = "Win Naginata";
        endpoints = <CDIS_EP_BLE(1)>;

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <INT5>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <INT4>; };
    };

    /* endpoints 省略は既定（フォールバック）プロファイル */
    cdis_profile_default: cdis_profile_default {
        compatible = "zmk,chord-input-profile";
        profile-id = <2>;
        label = "Default";
        suppress-layer-default; /* 起動時デフォルト通常配列 */

        en { compatible = "zmk,chord-input-source"; source-id = <0>; layer = <0>; keycode = <LANG2>; };
        ja { compatible = "zmk,chord-input-source"; source-id = <1>; layer = <LAYER_NAGINATA>; keycode = <LANG1>; };
    };
};
```

| property | 必須 / 既定 | 用途 |
| --- | --- | --- |
| `profile-id`（profile） | 任意（`0..=254`、省略時は連番） | プロファイル識別 ID（`&cdis_prof <id>` や `chordis-bridge` の切替対象。重複・`255` はビルドエラー） |
| `label`（profile） | 任意（UTF-8 最大 24 byte） | プロファイル表示名（`chordis-bridge` メニュー表示・名前指定に使用） |
| `endpoints`（profile） | 任意（省略時は既定プロファイル） | 既定適用する接続先 ID 配列（`CDIS_EP_USB`, `CDIS_EP_BLE(0..15)`） |
| `suppress-layer-default`（profile） | 任意（boolean、既定 `false`） | 起動時および切断リセット時のレイヤー抑止初期値 |
| `source-id`（source） | 必須（`0..=254`） | 入力ソース ID（同一プロファイル内の重複・`255` はビルドエラー）。`0` が基準の英数ソース、`1..=254` は対等 |
| `layer`（source） | 任意（既定 `0`） | 対応するキーボードレイヤー（`0` は default layer） |
| `keycode`（source） | 必須 | `&cdis_src` 押下時に OS へ送る単一 ZMK encoded keycode（無送信なら明示的に `0` または `NONE`） |

keymap には `&cdis_src 0`（英数）、`&cdis_src 1`（日本語）、および必要に応じて
`&cdis_layer CDIS_LAYER_TOGGLE` / `CDIS_LAYER_ENABLE` / `CDIS_LAYER_DISABLE`、
`&cdis_prof <profile-id>` / `CDIS_PROF_NEXT` / `CDIS_PROF_PREV` / `CDIS_PROF_RESET` を配置する。
プロファイル定義と `&cdis_layer` / `&cdis_prof` は USB・BLE の両方で動作し、`CONFIG_ZMK_CHORDIS_HOST_SYNC=n` でも利用可能である。

## ホスト入力ソース同期（オプトイン・プロトコル v4）

`build.yaml` の central ターゲットに `snippet: chordis-host-sync-hid` を追加し、
上記の `zmk,chord-input-source` / `zmk,chord-input-profile` ノードで各入力ソース ID と
レイヤーの対応を定義する。アクティブプロファイルに `layer > 0` のソースが 0 件の場合は
ビルドエラーにはならず、レイヤー自動連動が自動で無効（`source_id` 同期のみ）になる。
ホスト OS に `chordis-bridge` を入れていない端末でも、同じプロファイル定義を使って手動の
`&cdis_src <id>` / `&cdis_layer <mode>` / `&cdis_prof <arg>` でそのまま動作する。

- **多言語・複数入力ソースマッピング＋動的プロファイル双方向同期**:
  プロトコル v4（20 byte 固定バイナリ）ではホストから数値入力ソース ID（`0..=254`、`0xFF` = 未マップ）・
  `SUPPRESS_LAYER`・`SET_PROFILE`・`GET_PROFILE`（UTF-8 ラベル取得）を受け入れるとともに、キーボード側の
  `&cdis_layer` / `&cdis_prof` 切替を `EVT` でホスト UI へ即時反映し、`&cdis_src`・`&cdis_layer`・`&cdis_prof`・
  エンドポイント切替時のオンデマンド生存確認（既定 500 ms）により bridge 異常終了時も自動で通常動作へ復帰する。
- **通常配列（Chordis 未使用）での単体利用**: `CONFIG_ZMK_BEHAVIOR_CHORDIS=n` の
  キーボードでも `CONFIG_ZMK_CHORDIS_HOST_SYNC=y`（または snippet）を有効化できる。
  この場合 `zmk,chord-input-source` を定義しなくてもビルドでき、数値 `source_id` /
  `ime_on` 同期・default layer 上での `auto-off-keys`・ZMK イベント通知（および任意で
  定義した `zmk,chord-input-source` によるレイヤー連動）が動作する。
- **公開 C API / ZMK イベント**（`CONFIG_ZMK_CHORDIS_HOST_SYNC` の有無にかかわらずコア側で利用可能）:
  - `chordis_get_state(struct chordis_state *out)` / `chordis_state_pack_flags()`（`<zmk-chordis/state.h>`）：アクティブエンドポイントの統一状態スナップショット（`source_id`, `active_layer`, `endpoint`, `profile_id`, `ime_on`, `layer_suppressed`, `helper_known`, `pt_word`, `pending_off`, `source_registered`, `no_source_layers`）を取得
  - `zmk_chordis_state_changed` イベント（`<zmk-chordis/events/state_changed.h>`、`struct chordis_state state` と変化項目ビットマスク `uint16_t changed`）
  - Host Sync 個別ヘルパー：`chordis_host_sync_is_helper_known(ep)` / `chordis_host_sync_get_source_id()` / `chordis_host_sync_is_ime_on()` / `chordis_host_sync_is_layer_suppressed()`（`<zmk-chordis/host_sync.h>`）
- BLE 専用ボード（`CONFIG_ZMK_USB=n`）では、snippet を使わず `.conf` に
  `CONFIG_ZMK_CHORDIS_HOST_SYNC=y` を直接指定する。
- `zmk-raw-hid` や `zmk-gaze-switch` など `HID_1` を使う別モジュールと併用する
  場合は、`CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE="HID_2"` と
  `CONFIG_USB_HID_DEVICE_COUNT=3` のように調整する。

プロトコルと詳細な動作仕様は [ホスト IME 同期 設計仕様書](host-ime-sync-spec.md)
および [Chordis 入力仕様](chordis-spec.md) を参照すること。

## 関連文書

- [Chordis 入力仕様](chordis-spec.md)
- [ホスト IME 同期 設計仕様書](host-ime-sync-spec.md)
- [Getting Started](getting-started.md)
- [薙刀式プリセット チートシート](naginata-cheatsheet.md)
- [NICOLA プリセット チートシート](nicola-cheatsheet.md)
- [Design and Architecture](design.md)
