# Chordis 入力方式仕様書

この文書は、`zmk-chord-input-system`（以下 Chordis）の入力方式を規定する。
構成と記述粒度は、NICOLA 日本語入力コンソーシアムの
[NICOLA配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm) に合わせている。

Chordis は NICOLA の同時打鍵判定を基礎とするが、NICOLA 配列だけを実装するもの
ではない。薙刀式などの文字キー同士のコンボ、最大4種類のシフト、文字キー内蔵
hold-tap、ZMKのレイヤーおよびbehaviorとの協調を扱う。そのため、NICOLAと異なる
動作を意図的に採用している箇所がある。

本文中の「NICOLAとの差分」は、原規格と異なることを認識したうえで採用した
Chordisの仕様を示す。

この文書はChordisの規範仕様である。実装または他の解説文書と矛盾する場合は、
意図的な仕様変更が別途決定されない限り、この文書へ適合するよう修正する。

---

## 本文

## 1. 適用範囲

この仕様は、ZMK上で動作するChordisの次の事項を規定する。

- 文字キー、シフトキーおよび親指キーの論理的な役割
- 単独打鍵、シフト打鍵、文字コンボの判定
- 複数キーが重なった場合の割り当て
- 文字キー内蔵hold-tapの解決
- かなまたは生のZMK keycodeの出力
- Chord Input layer、OSのIMEおよび外部behaviorとの協調
- タイムアウト、復旧境界およびエラー時の処理

物理キーの形状、間隔、傾斜、分割方法、通信方式および特定キーボード上の絶対位置
は規定しない。

ChordisはOS側のかな漢字変換を行わない。かなは原則としてローマ字HID列へ変換し、
ローマ字入力が有効なOSの日本語IMEへ送る。

英数入力そのものの配列は規定しない。ただし、Chord Input layerから英数入力へ
パススルーするときは、同じ物理位置のdefault layer bindingを使用する。

> **NICOLAとの差分:** NICOLA規格はかな漢字モードにおける標準配列と文字選択を
> 規定する。Chordisは配列を固定せず、NICOLA以外の配列、文字コンボ、追加シフト、
> hold-tapおよび非かなkeycodeを扱う汎用入力エンジンである。

## 2. 用語の意味

### 2.1 打鍵

物理キーを押してから離すまでの操作をいう。押下をON、解放をOFFまたはreleaseと
呼ぶ。

### 2.2 文字キー

`zmk,behavior-chord-input` behaviorが配置されたキーをいう。各文字キーは次の
最大5面を持つ。

1. 単独面
2. shift 0面
3. shift 1面
4. shift 2面
5. shift 3面

各面には、かなID、`KANA_NONE`、または生のZMK encoded keycodeを割り当てられる。

### 2.3 シフトキー

`zmk,behavior-chord-input-thumb` behaviorが配置され、文字キーのシフト面を選択する
キーをいう。論理シフトは `shift 0` から `shift 3` までの4種類である。

標準NICOLAプリセットでは、`shift 0`を左親指、`shift 1`を右親指として使用する。
薙刀式などでは、これらをcenter shiftその他のシフトとして利用できる。

### 2.4 親指キー

この文書では、シフトキーのうちNICOLAの左右親指に相当するもの、または単独tap
bindingを持つChordisシフトキーを、文脈に応じて親指キーと呼ぶ。

### 2.5 親指単独打鍵

親指キーが文字入力に使われずに押して離された操作をいう。Chordisはその親指に
設定されたtap bindingをpress、releaseの順にinvokeする。標準プリセットでは
`SPACE`を割り当てる。

### 2.6 単独打鍵

文字キーがシフトおよび文字コンボに使われず、単独面を出力する操作をいう。

### 2.7 シフト打鍵

文字キーと論理シフトが組になり、そのシフト面を出力する操作をいう。親指先行
（Prefix）と文字先行（Postfix）の両方を含む。

### 2.8 文字コンボ

2つまたは3つの文字キーの面に割り当てられた値を、現在アクティブな配列（`zmk,chord-input-layout`）が参照する登録済みcombo set（`zmk,chord-input-combo-set`）によって1つの結果へ変換する操作をいう。2キーcomboを2段連鎖させた3キー入力をchain combo、`keys`へ3要素を指定して2キー中間出力を持たずに3キー同時押しだけで成立する登録を直接3キーcomboと呼ぶ。

### 2.9 combo candidate

現在アクティブな配列のcombo setにおいて、いずれかの面が有効なcomboの入力として登録されている文字キーをいう。アクティブな配列がcombo setを参照していない場合、どの文字キーもcombo candidateとはみなさない。

### 2.10 hold-tap文字キー

かな面に加えて`hold-behavior`を持ち、tapなら文字入力、holdなら指定behaviorとして
動作するChordis文字キーをいう。通常のZMK hold-tapで外側から包まず、Chordisの
イベントキャプチャと状態機械で判定する。未確定中は後続の`position_state_changed`
イベントを捕捉し、tapまたはholdの決着後にZMKのイベント配送経路へ再送出する。

### 2.11 tracker

未確定の文字、hold-tap、確定済みholdなどを物理positionと押下時刻に結び付けて
保持する内部レコードをいう。論理順序は格納slotではなく押下時刻で決まる。同時刻
の場合はpositionで順序を確定する。

### 2.12 同時打鍵判定時間

文字キーと親指キーを同一のシフト打鍵候補とみなす押下時刻差の上限をいう。
`timeout-ms`で設定し、既定値は100 msである。

### 2.13 default layer

ZMKが返す現在のdefault layerをいう。Chordisのパススルーは、途中のactive layer
ではなくdefault layerの同一positionを直接参照する。

### 2.14 配列設定（`zmk,chord-input-layout`）とコンボセット（`zmk,chord-input-combo-set`）

同一キーボード上に複数種類の同時打鍵配列レイヤー（例: NICOLAレイヤーと薙刀式レイヤー）を共存させるため、Chordisは入力設定を次の2階層へ分離する。

- **グローバル設定（`zmk,chord-input-config`、最大1件）**: OS・キーボード共通の機能（`auto-off-keys`、`auto-off-ime-keycode`、`passthrough-behaviors`）および全配列共通の既定値を保持する。
- **配列設定（`zmk,chord-input-layout`、最大8件）**: 対象レイヤー番号配列（`layers`、必須）ごとに、有効化するコンボセット群（`combo-sets`、任意・省略時はコンボ無効・記述順で先勝ち優先）と、親指シフト方式・同時打鍵タイミング・コンボ設定・hold-tap既定値の上書きを保持する。配列設定で省略された項目はグローバル設定を継承し、さらに省略された場合は組み込み既定値を使用する。

文字コンボはすべて`zmk,chord-input-combo-set`（最大32件）の子ノードとして定義する。複数の配列設定が同一の`zmk,chord-input-combo-set`を共有して参照でき、各配列は`combo-sets`の先頭に上書き用セットを並べることで一部コンボの結果変更や打ち消し（`result = <KANA_NONE>;`）を配列単位で適用できる。

実行時のアクティブ配列設定は次の規則で切り替える。

1. `&cdis_src`、`&cdis_layer`または外部ホスト同期によりソースレイヤーが切り替わったとき、遷移先レイヤーが`layers`に含まれる配列設定へ即座に切り替える。
2. ZMK標準の`&to`・`&tog`・`&mo`等によりレイヤーが変化した場合も含め、文字キーまたは親指キーの押下時に`event.layer`に対応する配列設定が現在のアクティブ配列設定と異なる場合は、旧配列設定の規則で未確定入力をflushしてから新しい配列設定へ切り替える。
3. どの配列設定の`layers`にも含まれないレイヤー上でChordisキーが押下された場合は、グローバル設定の既定値およびコンボ無効（`combo-sets`なし）へフォールバックする。

`layers`の省略・空配列・範囲外、複数配列設定間での同一レイヤー番号の重複、配列設定上限（8件）超過およびコンボセット上限（32件）超過はいずれもビルドエラーとする。

## 3. キーの配列

### 3.1 配列の一般則

Chordisコアは文字キーと親指キーの物理位置を固定しない。behaviorが配置された
positionによってキーの役割を決める。

- `&cdis_nc_*` / `&cdis_ng_*` 等: 文字キー
- `&cdis_nc_thumb_*` / `&cdis_ng_thumb_*` 等: 親指または追加シフトキー
- `&cdis_src <source_id>`: 入力ソース（layer および OS 入力ソース）切替
- `&cdis_layer <mode>`: Chordis ソースレイヤー有効／無効（通常配列モード）切替
- `&cdis_prof <arg>`: 入力ソースプロファイル（ソースリスト）切替
- `&cdis_pt_word`: 一時的ASCII passthrough
- `&cdis_pt_hold`: 押下中のみのdefault layer passthrough（IME非切替）
- その他のbinding: Chordis文法に直接参加しないキー

Chord Input layerはdefault layerより上かつNumber、Symbol、Function、Scrollなどの一時レイヤーより下へ配置する。複数のChord Input layer（例: NICOLAレイヤーと薙刀式レイヤー）を共存させる場合は、`zmk,chord-input-layout`の`layers`で各レイヤーを対応する配列設定へ割り当てる。

### 3.2 NICOLAプリセット

`cdis-nicola.dtsi`はNICOLA規格書（2018年11月正誤表反映）のかな領域（D・C・B段の32キー）およびJIS規格提案（NICOLA-J／F型）のE段（数字・記号親指シフトの11キー）の全43文字キー、左右親指キー、および配列設定`cdis_layout_nicola`（`thumb-shift-mode = "oneshot"`、コンボ無効）を提供する。

- B01単独はピリオド、B10単独は中点とする
- 左右領域に厳密準拠し、小書き専用キーの反対側親指面（空き面）は`KANA_NONE`とする（左領域のD01「ぁ」・B01「ぅ」は左親指のみ、右領域のC10「っ」・B10「ぉ」は右親指のみ）
- D12は論理配置として単独が濁点（`KANA_DAKUTEN`）、シフトが半濁点（`KANA_HANDAKUTEN`）を持つ。ただし、ローマ字出力バックエンドでは直前のかなへ単独の濁点／半濁点を後付け合成する汎用ASCII綴りが存在しないため、現行実装ではD12単独／シフトともに無出力とする
- E段（E01〜E11）は単独で数字・ハイフン（`1`〜`0`、`-`）、左右いずれの親指との同時打鍵でもNICOLA-J／F型の記号（`？` `／` `〜` `「` `」` `［` `］` `（` `）` `『` `』`）に対応するASCII記号を送出する。通常のShiftキー押下時は第8章のmodifier passthroughによりdefault layerの同位置（上段左記号）へ透過する。なお、ローマ字出力バックエンドの制約上、E02の`/`はIME設定により「・」となる場合があり、E06・E07の`[`・`]`はE04・E05と同じく「「」・「」」へ変換され、E10・E11の`{`・`}`の確定字形（「『」・「』」または「｛」・「｝」）はOS側IMEに依存する

NICOLAプリセットの`shift 0`は左親指（`&cdis_nc_thumb_l`）、`shift 1`は右親指（`&cdis_nc_thumb_r`）とする。shift 2およびshift 3は使用しない。

プリセットが提供する論理配置は次のとおりである。

```text
数字左(E01-E05, 5): &cdis_nc_1  &cdis_nc_2  &cdis_nc_3  &cdis_nc_4  &cdis_nc_5
数字右(E06-E11, 6): &cdis_nc_6  &cdis_nc_7  &cdis_nc_8  &cdis_nc_9  &cdis_nc_0  &cdis_nc_minus
上段左(D01-D05, 5): &cdis_nc_kuten  &cdis_nc_ka  &cdis_nc_ta  &cdis_nc_ko  &cdis_nc_sa
上段右(D06-D12, 7): &cdis_nc_ra  &cdis_nc_ti  &cdis_nc_ku  &cdis_nc_tu  &cdis_nc_comma  &cdis_nc_touten  &cdis_nc_dakuten
中段左(C01-C05, 5): &cdis_nc_u  &cdis_nc_si  &cdis_nc_te  &cdis_nc_ke  &cdis_nc_se
中段右(C06-C10, 5): &cdis_nc_ha  &cdis_nc_to  &cdis_nc_ki  &cdis_nc_i  &cdis_nc_nn
下段左(B01-B05, 5): &cdis_nc_period  &cdis_nc_hi  &cdis_nc_su  &cdis_nc_hu  &cdis_nc_he
下段右(B06-B10, 5): &cdis_nc_me  &cdis_nc_so  &cdis_nc_ne  &cdis_nc_ho  &cdis_nc_nakaguro
親指  (A01/A02, 2): &cdis_nc_thumb_l SPACE  /  &cdis_nc_thumb_r SPACE
```

### 3.3 薙刀式プリセット

`cdis-naginata.dtsi`は薙刀式（v18 トップ版）の文字配置、center shift（`&cdis_ng_thumb_l` / `&cdis_ng_thumb_r`ともに`shift 0`）、配列設定`cdis_layout_naginata`（`thumb-shift-mode = "continuous"`）、拗音・濁音・半濁音・小書き・外来音・特殊2キーコンボ（`V+M`→`RET`、`F+G`→`&cdis_src 0`、`H+J`→`&cdis_src 1`）の各`zmk,chord-input-combo-set`および非かなkeycode面を提供する。

プリセットが提供する論理配置は次のとおりである。

```text
上段左: &cdis_ng_kogaki  &cdis_ng_ki  &cdis_ng_te  &cdis_ng_si  &cdis_ng_left
上段右: &cdis_ng_right  &cdis_ng_bspc  &cdis_ng_ru  &cdis_ng_su  &cdis_ng_he
中段左: &cdis_ng_ro  &cdis_ng_ke  &cdis_ng_to  &cdis_ng_daku_l  &cdis_ng_xtu
中段右: &cdis_ng_ku  &cdis_ng_daku_r  &cdis_ng_i  &cdis_ng_u  &cdis_ng_chou
下段左: &cdis_ng_ho  &cdis_ng_hi  &cdis_ng_ha  &cdis_ng_hdaku_l  &cdis_ng_so
下段右: &cdis_ng_ta  &cdis_ng_hdaku_r  &cdis_ng_nn  &cdis_ng_ra  &cdis_ng_re
親指:   &cdis_ng_thumb_l SPACE  /  &cdis_ng_thumb_r SPACE
```

### 3.4 新下駄配列プリセット

`cdis-shingeta.dtsi`は新下駄配列（kouy氏原典・2015年6月改定の`[5]+[L]→ゎ`反映）の主要3段（D・C・B段の32キー、`:`/`'`位置の`[BS]`は`ZMK_NC_PASSTHROUGH`による`&kp BSPC`）および最上段（E段の数字11キー`1`〜`0`・`-`）の全43キー、配列設定`cdis_layout_shingeta`（`default-combo-match-mode = "unshifted-only"`、`timeout-ms = <1>`、`combo-max-gap-ms = <80>`）、および4つの`zmk,chord-input-combo-set`（中指シフト`cdis_combos_shingeta_middle`、薬指シフト`cdis_combos_shingeta_ring`、拗音シフト`cdis_combos_shingeta_youon`、最上段シフト`cdis_combos_shingeta_numrow`）を提供する。

- 親指シフトキーは使用しない（親指位置は通常のZMK bindingを自由に配置できる）
- シフト兼務の6文字キー（左手`D`＝か・`S`＝と、右手`K`＝い・`L`＝し・`I`＝こ・`O`＝が）を含むすべての同時打鍵を、単打面（`keys[0]`）同士の無順序2キー文字コンボ（計109件：主要3段81件＋最上段28件）として定義する
- `:`/`'`位置の`&cdis_sg_bspc`は`zmk,behavior-chord-input-passthrough`で`&kp BSPC`を包むため、保留かなを自動確定しつつ即時発火・OSキーリピート・修飾キー透過を両立する
- 最上段シフト（小書き母音・`ゃゅょゎ`・`みゃ/びゃ/ぴゃ`行・記号`，「」;@`／`．():*`）は独立した`cdis_combos_shingeta_numrow`へ分離しており、数字段を持たないキーボードでは配列設定の`combo-sets`から差し替えまたは除外できる。なお記号類の最終字形はE段NICOLAと同じくホストOS・IME設定に依存する
- 2キー目押下時に即出力したい場合は、配列設定側で`combo-commit-mode = "on-press";`を指定できる

プリセットが提供する論理配置は次のとおりである。

```text
数字左(E01-E05, 5): &cdis_sg_1  &cdis_sg_2  &cdis_sg_3  &cdis_sg_4  &cdis_sg_5
数字右(E06-E11, 6): &cdis_sg_6  &cdis_sg_7  &cdis_sg_8  &cdis_sg_9  &cdis_sg_0  &cdis_sg_minus
上段左(D01-D05, 5): &cdis_sg_chou  &cdis_sg_ni  &cdis_sg_ha  &cdis_sg_touten  &cdis_sg_ti
上段右(D06-D11, 6): &cdis_sg_gu  &cdis_sg_ba  &cdis_sg_ko  &cdis_sg_ga  &cdis_sg_hi  &cdis_sg_ge
中段左(C01-C05, 5): &cdis_sg_no  &cdis_sg_to  &cdis_sg_ka  &cdis_sg_nn  &cdis_sg_xtu
中段右(C06-C11, 6): &cdis_sg_ku  &cdis_sg_u  &cdis_sg_i  &cdis_sg_si  &cdis_sg_na  &cdis_sg_bspc
下段左(B01-B05, 5): &cdis_sg_su  &cdis_sg_ma  &cdis_sg_ki  &cdis_sg_ru  &cdis_sg_tu
下段右(B06-B10, 5): &cdis_sg_te  &cdis_sg_ta  &cdis_sg_de  &cdis_sg_kuten  &cdis_sg_bu
```

### 3.5 カスタム配列

利用者は次の変更を行える。

- keymap上で既存behaviorを再配置する
- 既存behaviorの3〜5面を上書きする
- 新しい文字behaviorを定義する
- 新しい文字comboを登録する
- 親指tap bindingを変更する
- shift 2およびshift 3を使用する
- かな面へカーソル、Backspaceなどのkeycodeを配置する

> **NICOLAとの差分:** NICOLAは左右領域と標準文字配置を規定する。Chordisでは
> NICOLAプリセットだけがその配置に従い、コアは配置を規定しない。また、最大4
> シフト、5面、任意の親指tap bindingおよび非かなkeycodeを許可する。

## 4. 文字の選択

### 4.1 単独面

文字キーがシフト、文字コンボまたはholdへ解決されなかった場合、`keys[0]`を出力
する。

### 4.2 シフト面

論理シフト`n`と文字キーが組になった場合、`keys[n + 1]`を出力する。

対応面が`KANA_NONE`なら何も出力しない。別のシフト面へfallbackしない。

### 4.3 かなID

かなIDはChordisのromaji tableを参照し、1文字以上のASCII keycode列へ変換する。
各ASCII keycodeはpressとreleaseを同期的に発生させる。

例:

- `KANA_KA` → `k`, `a`
- `KANA_SI` → `s`, `i`
- `KANA_KYA` → `k`, `y`, `a`
- `KANA_WI` → `u`, `x`, `i`（主要IME間で共通に変換される分解綴りを採用。同様に `KANA_WE`→`uxe`、`KANA_WO2`→`uxo`、`KANA_TU2`→`toxu`、`KANA_DU2`→`doxu`、`KANA_VYU`→`vuxyu`、`KANA_FYU`→`huxyu`、`KANA_DYE`→`dixe`、`KANA_TSA`→`tuxa`、`KANA_KWA`/`KWI`/`KWE`/`KWO`/`KWA2`→`kuxa`/`kuxi`/`kuxe`/`kuxo`/`kuxwa`、`KANA_GWA`/`GWI`/`GWE`/`GWO`/`GWA2`→`guxa`/`guxi`/`guxe`/`guxo`/`guxwa`）

句読点のうち `KANA_KUTEN` と `KANA_PERIOD` はともに `.`、`KANA_TOUTEN` と `KANA_COMMA` は
ともに `,` として送出し、実際に確定する全角記号はOS側IMEの句読点設定に従う。
`KANA_DAKUTEN`、`KANA_DAKUTEN_L`、`KANA_DAKUTEN_R`、`KANA_HANDAKUTEN`、
`KANA_HANDAKUTEN_L`、`KANA_HANDAKUTEN_R` および `KANA_KOGAKI` は文字コンボ専用の
マーカーIDであり、単独で出力対象になっても何も送信しない。左右別の
`_L`/`_R` マーカーを使うことで、薙刀式の異手同時押し（クロスハンド）制約を
コンボ登録側で表現できる。

ChordisはOSのIMEがこれらをかなへ変換することを前提とする。

### 4.4 生のZMK keycode

`CDIS_RAW_KEYCODE_THRESHOLD`以上の値は、かなIDではなくZMK encoded keycodeとして
扱い、pressとreleaseを1回ずつ送る。`CDIS_KEY()`はDTS上で意図を明示するための
記法である。

### 4.5 文字コンボによる選択

文字コンボは`zmk,chord-input-combo-set`の子ノードとして登録し、`keys`に2要素または3要素のかなID／マーカーID／`CDIS_KEY()`配列を指定する（要素数2未満または3超過はビルドエラーとする）。現在アクティブな配列（`zmk,chord-input-layout`）の`combo-sets`に含まれるコンボだけが照合対象となり、押下順に関係なく成立時に出力を実行する。出力先には次のいずれか一方を排他的に指定する（両方未指定または両方指定はビルドエラーとする）。

- `result`: かなIDまたは`CDIS_KEY()`でエンコードした生のZMK keycode。`KANA_NONE`（`0`）を指定した場合は**打ち消し（無効化）エントリ**として扱い、出力を持たず下位優先度セットの同一`keys`組をその配列でのみ無効化する
- `bindings`: 単一のZMK behavior binding（例: `<&cdis_src 0>`）。成立時はengine lock
  解放後にpress、releaseの順で1回tap実行し、release失敗時は5.9.8のbinding release
  再試行へ委ねる。behavior bindingを結果に持つコンボは2段chain comboの1段目中間値に
  はならない

同一配列の`combo-sets`に複数のコンボセットが列挙されている場合、優先順位と上書き／打ち消しは次の規則で解決する。

1. **セット優先順位**: `combo-sets`の記述順（先頭が最優先）を優先度とする。同一セットが重複列挙された場合は最初の出現位置の優先度を採用する。同一セット内に同じ無順序`keys`組が重複した場合はDevicetree上の先行子ノードを優先する。
2. **無順序`keys`組によるシャドウ**: 2キーコンボは2要素の無順序多重集合`{a, b}`、直接3キーコンボは3要素の無順序多重集合`{a, b, c}`を照合単位とし（2キーと3キーは互いに干渉しない）、同一の無順序`keys`組を持つエントリのうち最優先の1件のみを採用する。下位の同一`keys`組は`match-mode`の違いに関わらず完全にシャドウされる。
3. **打ち消しと候補除外**: 最優先エントリが`result = <KANA_NONE>`のとき、その`keys`組はアクティブ配列上で無効化され、文字コンボ照合・直接3キー照合・2段chain探索・`is_combo_candidate`判定（`combo-timeout-ms`待機やhold-tap競合猶予）のいずれにも参加しない。1段目の結果が上位セットで上書きされた場合も、2段chain探索は上書き後の結果に基づいて再構築する。
4. **直接3キーの異なる`keys`組間の優先順位**: 3つの物理キーの別々の面が複数の有効な直接3キーエントリに適合する場合は、所属セットの優先度が高いエントリ（同セット内では先行子ノード）を採用する。

どのかな面とシフト状態を探索対象とするかは、コンボごとの`match-mode`
（省略時はアクティブ配列の`default-combo-match-mode`、さらに省略時は`cdis_config`の`default-combo-match-mode`を継承、既定値`"any-face"`）
で制御する。

- `"any-face"`（既定）: 非シフト時は両キーの全5面を対象とし、シフト時は下の優先順位1〜4で探索する
- `"unshifted-only"`: 非シフト時のみ、両キーの単独面（`keys[0]`）同士でのみ成立する（シフト中は不成立）
- `"active-face-only"`: 非シフト時は両キーの単独面（`keys[0]`）同士のみ、シフト時は両キーの現在シフト面（優先順位1）同士のみで成立する
- `"shifted-only"`: シフト中のみ優先順位1〜4で成立する（非シフト時は不成立）

シフト中の優先順位は次のとおりとする。

1. 両キーの現在シフト面同士（`"any-face"` / `"active-face-only"` / `"shifted-only"`）
2. 先行キーの現在シフト面と、後続キーの任意面（`"any-face"` / `"shifted-only"`）
3. 先行キーの任意面と、後続キーの現在シフト面（`"any-face"` / `"shifted-only"`）
4. 両キーの任意面同士（`"any-face"` / `"shifted-only"`）

1 は押下順に依存しない。2 と 3 の両方に別々のコンボが競合登録されている場合に
限り、先行キーの現在シフト面（2）を優先する。非シフト時に成立し得ない
（`"shifted-only"`のみの）キーは非シフトのcombo candidateとして扱わず、シフト中に
成立し得ない（`"unshifted-only"`のみの）キーはシフト中のcombo candidateとして扱わない。

### 4.6 3キーコンボ（直接3キーおよびchain combo）

3キー入力では、非シフトの`CHAR_WAIT`において次の順に探索する。

1. 登録済み直接3キーcombo（`keys`の3つ組と3キーの全6順列を照合）
2. 2段chain comboの全組合せ
   - combo(1, 2)の結果と3
   - combo(1, 3)の結果と2
   - combo(2, 3)の結果と1

直接3キーcomboは任意の2キー部分集合だけでは出力を持たない（2キーcombo探索には参加しない）。直接comboがなくても、3キー目で直接3キーcomboまたはchain comboが成立し得る2キーは`combo_pending`として保留する。直接3キーcomboの`match-mode`は2キーcomboと同様とし、`"any-face"`では全5面、`"unshifted-only"`および`"active-face-only"`では単独面（`keys[0]`）のみを照合し、`"shifted-only"`は非シフト3キー探索の対象外とする。

`(t1, t2)` が `combo_pending` の状態で 3 キー目 `t3` が到着し、3 キーコンボ（直接3キーおよびchain combo）が不成立だった場合、`(t1, t2)` の直接2キーコンボ（`direct12`）と、`(t2, t3)` の直接2キーコンボ（`t2` が解放待ちでなくコンボ窓内であれば `direct23`）の両方を確認し、次で解決する。

- **`direct12 == NONE`（potential chain のみで保留していた場合）**: `t1` を単独面で確定・解放し、`combo_pending` を解除したうえで、`t3` を通常の 2 キー到着として再評価する（`t2 + t3` が直接コンボや potential chain なら新しい `combo_pending` へ入り、`t2` が未確定 hold-tap なら保持される）。ただし `t2` が既に解放済み（hold-commit 待ち）なら `t1`・`t2` をともに単独確定して `t3` を `CHAR_WAIT` へ入れる。
- **`direct12 != NONE` かつ `direct23 == NONE`（または `t2` が解放済み）**: `direct12` を確定出力して `t1`・`t2` を解放し、`t3` を `CHAR_WAIT` へ入れる。
- **`direct12 != NONE` かつ `direct23 != NONE`**: 5.3 と同様に押下間隔 `d1 = t2押下時刻 - t1押下時刻` と `d2 = t3押下時刻 - t2押下時刻` を比較する。
  - `d1 <= d2`: `direct12` を確定出力して `t1`・`t2` を解放し、`t3` を `CHAR_WAIT` へ入れる。
  - `d1 > d2`: `t1` を単独面で確定・解放し、`(t2, t3)` を新しい `combo_pending` とする。

> **NICOLAとの差分:** NICOLAの文字選択は単独、左親指、右親指の3面である。
> Chordisは最大5面、文字同士のcombo、chain comboおよび生keycodeを追加する。

## 5. 同時打鍵

### 5.1 同時打鍵による文字の選択

文字キーと親指キーの押下順は問わない。

- 親指ON → 判定時間内に文字ON: Prefix
- 文字ON → 判定時間内に親指ON: Postfix

判定時間内に有効な組が成立すれば、対応するシフト面を選択する。

`timeout-ms`は1〜300 msの範囲で設定できる。既定値は100 msである。NICOLAが
実験上妥当とする50〜200 msの外も設定可能だが、利用者が意図して選択する値とする。

### 5.2 文字単独打鍵の確定

#### 5.2.1 通常文字

通常文字は文字ONでbufferされる。次のいずれかで単独面を確定する。

1. 判定時間が満了した
2. 別の文字キーがONになり、両者にcomboまたはchain comboの可能性がない
3. flushまたは外部binding境界が発生した

通常文字が判定時間内にOFFになっても、それだけでは直ちに確定しない。trackerを
判定時間内は保持し、後から親指が到着した場合はPostfixシフト候補にできる。

> **NICOLAとの差分:** NICOLA 5.3では、文字キーOFFは判定時間内でも単独打鍵を
> 確定する。Chordisの通常文字はrelease後も判定窓の残りでPostfix親指を受理する。
> これはChordisが採用した、原規格より寛容なPostfix入力である。

#### 5.2.2 combo candidate

combo candidateは、押下から`combo-timeout-ms`が満了するまで文字comboの相手を
受け付ける。既定値は300 ms、設定範囲は1〜1000 msである。`combo-max-gap-ms`が
0より大きい場合、2キーの押下時刻差（3キーchainでは直前キーとの押下時刻差）が
`combo-max-gap-ms`を超える組はcomboとして受け付けない（既定値0＝`combo-timeout-ms`
をそのまま使用、設定範囲0〜1000 ms）。

combo candidateが相手なしでOFFになった場合、そのreleaseで単独面を確定する。
OFFより先に`combo-timeout-ms`が満了した場合は、押し続けていても単独面を確定する。
いずれの場合も、確定後に親指やcombo相手が到着しても遡及しない。

2キーの直接文字コンボをいつ確定するかは、アクティブ配列（`zmk,chord-input-layout`、省略時は`&cdis_config`を継承）の`combo-commit-mode`で制御する。

- **`"on-release"`（既定）**: 2キー目押下時は`combo_pending`で保留し、解放・3キー目到着・親指到着・タイムアウトで確定する。下記の交差解放ロールオーバー判定、3キー目との`d1`/`d2`距離比較（4.6）および後追い親指との結合（5.8.3）がすべて有効となる。
- **`"on-press"`（押下即確定）**: 非シフトの`CHAR_WAIT`で2キー直接コンボが成立したとき、次の2条件をともに満たす場合に限り2キー目押下時点で即座に結果を出力し、両キーのtrackerを解放する（後続の物理releaseは無視される）。
  1. 先行キー・後続キーのいずれも未確定hold-tapでない（内蔵hold-tapのtap/hold判定を阻害しない）
  2. 当該2キー組が2段chain comboの1段目にも、直接3キーcomboまたは別経路の2段chainの部分集合にもなり得ない（3キーコンボの成立機会を奪わない）
  - `"on-press"`で即確定した2キー組に対しては、解放順に基づく交差解放ロールオーバー判定（`combo-sequential-*`）、3キー目到着時の`d1`/`d2`距離比較、および後追い親指によるshifted combo化は適用されない。ロールオーバー誤爆の抑止は`combo-max-gap-ms`によって制御する。

`combo_pending`で保留された2キーのcombo candidate `(t1, t2)`（`t1`が先行、`t2`が後続）が解放されたときの同時／逐次判定は次のとおりとする。

- **入れ子解放（後続`t2`を先に離す: `t1 ON → t2 ON → t2 OFF`）**: 常に同時打鍵としてcomboを成立させる。
- **交差解放（先行`t1`を先に離す: `t1 ON → t2 ON → t1 OFF`）**:
  - `t1_gap = t2のON時刻 - t1のON時刻`
  - `t2_overlap = t1のOFF時刻 - t2のON時刻`
  - `m_c = combo-sequential-min-overlap-ms`（既定20 ms、範囲0〜500 ms、0で無効）
  - `n_c = combo-sequential-ratio-threshold`（既定1、範囲0〜5、0で無効）
  - `m_c > 0 && t2_overlap < m_c`、または `n_c > 0 && t1_gap > t2_overlap × n_c` なら逐次打鍵（ロールオーバー）と判定し、`t1`だけを単独面で確定・解放して`t2`を`CHAR_WAIT`に残す。また、`(t1, t2)`が直接comboを持たないpotential chain保留であり、`t2`がまだ押下中（hold-commit待ちでない）のときも、`t1`だけを単独面で確定・解放して`t2`を`CHAR_WAIT`に残す。それ以外は同時打鍵としてcomboを成立させる。

hold-tap文字がcombo candidateでもある場合、`combo-timeout-ms`の満了はcombo相手の
受付だけを終了する。文字のtap/holdは、そのキーのhold-tap規則によって引き続き
判定する。

> **NICOLAとの差分:** 文字キー同士のcomboはNICOLAに存在しない。Chordisの
> combo candidateでは、releaseと有限の専用時間窓を確定条件として扱う。

#### 5.2.3 hold-tap文字

hold-tap文字がholdへ確定せずtapとして決着した場合、hold資格を外した通常文字または
combo candidateとして扱う。

- combo candidateでない場合、単独OFFでtap確定した後も5.2.1と同じく残りの
  `timeout-ms`窓の間は`CHAR_WAIT`に残り、後追い親指シフト（Postfix）を受理する
  （次の文字到着またはタイムアウトで単独面を確定する）。
- combo candidateである場合、または別trackerとのcombo・rolling・Postfix解決が
  保留されている場合は、通常のcomboおよび親指シフトの解決規則に従う。

### 5.3 文字・親指・文字の割り当て

親指到着時に固定済みの文字comboグループがある場合、各構成trackerと親指の
押下間隔を個別に`timeout-ms`で判定する。

- 全構成trackerが判定窓内なら、グループ全体を不可分な文字候補として親指と
  組み合わせる。グループの一部だけを選んだり、並存する別trackerへ
  組み替えたりしない。
- 一部だけが判定窓内なら、そのcomboを解消する。判定窓内にある全trackerのうち
  最も新しいものを親指と組み合わせ、それより前のtrackerは単独面として確定する。
  combo成立を先に検出していても、親指との時間的な重なりを優先する。
- 全構成trackerが判定窓外なら、固定済みcomboを親指なしの文字comboとして確定
  する。その後、ほかに判定窓内のtrackerがあれば、そのうち最も新しいものを
  親指と組み合わせる。なければ親指は新しい親指先行区間を開始する。

固定済みcomboグループがない状態で、文字先行の保留trackerが複数存在するときは、
親指到着時の判定窓内で押下時刻が最も新しいtrackerを文字aとして選ぶ。同時刻の
場合はpositionが大きいtrackerを新しいものとする。これは、comboやhold-tapに
よってNICOLAより多くのtrackerが並存し得るChordis固有の選択規則である。

選ばれた単独trackerのpositionは、その`CHAR_THUMB_WAIT` interactionが解決する
まで固定する。並存するhold-tap sidecarへ途中で組み替えない。

次の3押下が判定時間内にあるものとする。

```text
文字a ON → 親指s ON → 文字b ON
```

- `d1 = 親指sの時刻 - 文字aの時刻`
- `d2 = 文字bの時刻 - 親指sの時刻`

文字comboが優先して成立しない場合、次のように割り当てる。

- `d1 <= d2`: 文字aと親指sを組にし、文字bを次の判定（`CHAR_WAIT`）へ残す。`thumb-shift-mode = "continuous"` では文字bの解決時点でも親指sが物理的に押され続けていれば`THUMB_HELD`へ戻って後続文字のシフトとして継続するが、`thumb-shift-mode = "oneshot"` では親指sは文字aで消費済みとなり`THUMB_HELD`へ戻らない
- `d1 > d2`: 文字aを単独とし、親指sと文字bを組にする。5.5の親指先行規則に従い、`continuous`で文字bが通常文字ならシフト面を即時出力して`THUMB_HELD`へ移り、`oneshot`またはcombo candidateなら`THUMB_CHAR_WAIT`へ入る

同距離では先行文字を優先する。

文字aと文字bにシフト付き文字comboが登録されている場合は、距離比較より先に
comboを成立させる。`oneshot`ではcombo成立時点で親指sを消費済みとして`IDLE`
（または残存trackerがあれば`CHAR_WAIT`）へ移り、`continuous`では`THUMB_HELD`へ移る。

### 5.4 文字・親指・文字OFFの逐次判定（および`oneshot`での親指・文字・親指OFF）

次の順序を対象とする。

```text
文字a ON → 親指s ON → 文字a OFF
```

- `t1 = 親指sの時刻 - 文字aのON時刻`
- `t2 = 文字aのOFF時刻 - 親指sの時刻`
- `n = sequential-ratio-threshold`
- `m = sequential-min-overlap-ms`

判定は次の順に行う。

1. `t2 < m`なら逐次打鍵
2. それ以外で`t1 > t2 × n`なら逐次打鍵
3. それ以外は同時打鍵

逐次打鍵なら文字aを単独出力し、親指sは未使用・未消費の`THUMB_HELD`として残す。親指sを
そのまま離せば、設定された親指tap bindingを出力する。

同時打鍵なら文字aのシフト面を出力し、親指が文字選択に参加したことを記録して
単独tapを抑止する。親指がONである間、`continuous`では後続文字に対するシフトとして引き続き
有効であり、`oneshot`では消費済みとなり後続文字へ適用しない。

`thumb-shift-mode = "oneshot"`では、親指先行の`THUMB_CHAR_WAIT`における交差解放
（`親指a ON → 文字c ON → 親指a OFF`）にも対称な逐次判定（NICOLA 処理D相当）を適用する。
ただし、親指aが`timeout-ms`以上先行していた場合（`t1 = 文字cのON時刻 - 親指aのON時刻 >= timeout-ms`、
第6章6.1の緩慢な打鍵）は意図的なPrefixシフトとみなし、逐次判定を行わず同時打鍵として確定する。
`t1 < timeout-ms`かつ`t2 = 親指aのOFF時刻 - 文字cのON時刻`が`t2 < m`または`t1 > t2 × n`
を満たす場合は逐次打鍵と判定し、親指aの単独tapを出力して親指aを消費済みとし、文字cを
`CHAR_WAIT`へ残す（直後に別親指が来ればPostfixシフトも受理する）。

既定値は`n = 2`、`m = 20 ms`である。`n`は時間ではなく、`t2`へ掛ける無次元の
比率閾値である。`n`は1〜5、`m`は0〜500 msの絶対範囲
だけを検証し、`timeout-ms`との大小関係は強制しない。

### 5.5 親指先行中の文字入力

親指先行中の動作は、アクティブ配列（`zmk,chord-input-layout`、省略時は`cdis_config`を継承）の`thumb-shift-mode`によって切り替える。
プリセット既定値はNICOLAプリセット（`cdis_layout_nicola`）が`"oneshot"`、薙刀式プリセット（`cdis_layout_naginata`）が`"continuous"`、
DTSスキーマ省略時の既定値は`"continuous"`である。

#### 5.5.1 `"oneshot"`（NICOLA準拠モード）

親指が先に押されている（`THUMB_HELD`）状態で文字が押された場合、通常文字であっても
即時出力せず`THUMB_CHAR_WAIT`（NICOLA S5相当）へ入り、`timeout-ms`（combo candidateなら
`combo-timeout-ms`）を待つ。

1つの親指押下は最大1回の文字（または1回のシフト付き文字combo）で消費済み（`consumed`）
となる。確定後は親指が物理的に押し続けられていても`THUMB_HELD`へ戻らず、後続文字へ
シフトを適用しない（連続シフトを行わない）。

`THUMB_CHAR_WAIT`の解決規則は次のとおりとする。

- **2つ目の文字ON**: シフト付き文字comboが成立すればそれを出力して親指を消費済みとし
  `IDLE`（残存trackerがあれば`CHAR_WAIT`）へ移る。成立しなければ先行文字をシフト出力
  して親指を消費済みとし、2つ目の文字を通常の`CHAR_WAIT`へ入れる（hold-tap設定も有効）
- **対象文字OFF**: 固定済みシフト面で出力し、親指を消費済みとして`IDLE`／`CHAR_WAIT`へ移る
- **対象親指OFF**: 5.4の対称逐次判定（`t1 < timeout-ms`時）で逐次なら親指tap出力＋
  対象文字を`CHAR_WAIT`へ残す。それ以外は固定済みシフト面で出力し、親指を消費済みとして
  `IDLE`／`CHAR_WAIT`へ移る
- **タイムアウト**: 固定済みシフト面で出力し、親指を消費済みとして`IDLE`／`CHAR_WAIT`へ移る
- **別親指ON**: 5.6の処理Bに従う

#### 5.5.2 `"continuous"`（連続シフト／SandSモード）

親指が先に押されている場合、通常文字は押下時にシフト面を即時出力する。親指を
押し続ける限り、後続する通常文字にも同じ論理シフトを適用する。

combo candidateは即時出力せず`THUMB_CHAR_WAIT`へ入り、文字combo相手を待つ。
相手が来ればシフト付きcomboを探索し、来なければreleaseまたは安全タイマーで
シフト面を出力し、`THUMB_HELD`へ戻る。

> **NICOLAとの差分:** `"oneshot"`はNICOLA規格の1文字使い切り・S5保留に準拠する
> （親指単独のタイムアウト時はNICOLA第6章の緩慢な打鍵対応に従い、releaseまで待機する）。
> `"continuous"`は薙刀式などのSandS連続シフト配列向けにChordisが提供するモードである。

### 5.6 親指・文字・親指の割り当て

```text
親指a ON → 文字c ON → 親指b ON
```

- **`thumb-shift-mode = "oneshot"`**: NICOLA 5.4.2（処理B）に従い、`THUMB_CHAR_WAIT`
  で保留中の文字cと2つの親指a・bの押下間隔を比較して振り分ける。
  - `t1 = 文字cのON時刻 - 親指aのON時刻`
  - `t2 = 親指bのON時刻 - 文字cのON時刻`
  - `t1 < timeout-ms`かつ`t2 < timeout-ms`のとき:
    - `t1 <= t2`: 文字cと親指aを組にしてシフト出力し、親指aを消費済みとしたうえで、
      親指bで新しい`THUMB_HELD`を開始する（同距離では5.3およびNICOLA規格本文5.4.2と
      同じく先行組を優先する）
    - `t1 > t2`: 親指aを単独tap出力して消費済みとし、文字cと親指bを組にして
      `CHAR_THUMB_WAIT`へ移る
  - `t1 >= timeout-ms`（緩慢なPrefixシフト）または`t2 >= timeout-ms`のとき:
    再配分せず文字cと親指aをシフト出力して親指aを消費済みとし、親指bで新しい
    `THUMB_HELD`を開始する
- **`thumb-shift-mode = "continuous"`**: 文字cが通常文字なら押下時点で親指aにより
  即時出力済みであるため再配分しない。combo candidateとして`THUMB_CHAR_WAIT`に
  保留中だった場合は、親指bの到着で文字cを親指aのシフト面で確定（親指aを`used`化）
  し、親指bを新しい論理active親指として`THUMB_HELD`へ移る。

> **NICOLAとの差分:** `"oneshot"`はNICOLA 5.4.2の3キー再配分を実装する。
> `"continuous"`は連続シフトの低遅延を優先して再配分を行わない。

### 5.7 複数親指の重なり

Chordisは物理的に押されているすべての親指をposition別に保持し、`used`（文字シフト
または単独tapに使用済みか）および`oneshot`における`consumed`（1回限りのシフト権を
消費済みか）を**物理親指スロット単位**で管理する。複数シフトは合成しない。

#### 共通規則

- `CHAR_THUMB_WAIT`（文字a＋親指s保留中）に別の親指bが押された場合、文字aを親指sの
  シフト面で確定（親指sを`used`／`oneshot`では`consumed`化）し、親指bで新しい
  `THUMB_HELD`を開始する
- `THUMB_HELD`で未使用の親指aが押されている間に別の親指bが押された場合、**親指aの
  単独tapを即座に出力して親指aを`used`（`oneshot`では`consumed`）化**し、親指bを
  新しい論理active親指（`used = false`）とする。これにより「親指Space→別親指シフト文字」
  および「左右親指のSpace連打」のロールオーバーで出力順序と回数が保たれる
- `used == true`の親指が後から物理的に離されてもtapは出力しない

#### `"oneshot"`固有規則

- 消費済み（`consumed == true`）の親指は、物理的に押されたままでも論理的に無効で
  あり、`THUMB_HELD`へ復帰しない。別親指の開始・継続や後続文字の単独打鍵を妨げない
- 消費済み親指が物理的に離されても論理状態を変えず、tapも出力しない

#### `"continuous"`固有規則

- `used == true`のactive親指aが押されている間に別の親指bが押された場合、即座に
  論理active親指を親指b（`used = false`）へ切り替える（後押し親指優先）。親指aの
  tapは出力しない
- この状態で親指bを文字を打たずに離せば親指bの単独tapを出力し、残っている親指a
  （`used = true`を保持）が論理active親指へ復帰して連続シフトを継続できる
- 文字を打ってから親指aを先に離しても、親指bは自身の`used`状態を維持する
- non-active親指が`used == false`のまま離された場合は、その親指の単独tapを出力する

> **NICOLAとの差分:** `"oneshot"`はNICOLAの親指1回使い切りと複数親指遷移（S3/S4/S5
> での新親指到着）に準拠する。`"continuous"`は連続シフトを保ちつつ、後押し親指優先と
> 親指単位の`used`管理により左右親指ロールオーバー時のシフト化けとtap消失を防ぐ。

### 5.8 文字コンボの解決

#### 5.8.1 2キーcombo

新しい文字キーと複数の保留trackerがcomboを作れる場合、押下時刻が最も新しい
適合trackerを選ぶ。同時刻の場合はpositionで決定する。

選ばれた2trackerのidentityは`combo_pending`として固定する。別のhold-tap tracker
が同時に存在しても、押下順先頭の別trackerへ組み替えない。

#### 5.8.2 release

pending comboの参加キーがreleaseされたら、登録済みcomboを出力する。登録済み
comboが成立しなければ、両キーを各単独面として出力する。

#### 5.8.3 親指の到着

2キーpending中に親指が到着したら、両キーをtap役へ確定し、次の順に解決する。

1. 現在シフトを優先するshifted combo
2. 通常の文字combo
3. 両キーをそれぞれ現在シフト面で出力

親指参加後にhold-tap timerが遡及してholdへ変えることはない。

### 5.9 文字キー内蔵hold-tap

#### 5.9.1 基本判定・`flavor`・イベントキャプチャ

hold-tap文字は、押下時点で`quick-tap-ms`または`require-prior-idle-ms`により即tapへ
固定されない限り、未確定hold-tap（`undecided_ht`）となる。同時に未確定となる
Chordis hold-tapは最大1つとし、その間に到着する他キーの`position_state_changed`
イベントはイベントリスナー層で捕捉（`captured_events`）する。

ただし、`undecided_ht`の押下より前から物理的に押されていた先行キーのreleaseは捕捉
せずそのまま下流へ通過させる（他キーのrelease判定にも含めない）。

tap/holdの基本判定は`flavor`で指定する。per-keyの`"inherit"`（既定）は
アクティブ配列（`zmk,chord-input-layout`）の`default-hold-tap-flavor`、さらに省略時は`&cdis_config`の`default-hold-tap-flavor`（既定`"balanced"`）を継承する。

- **`"balanced"`（既定）**:
  - hold-tap自身のrelease → `TAP`
  - 捕捉した他キーのrelease → `HOLD`（割り込み確定。ただし5.9.5のpositional制約および5.9.6のChordis競合猶予を適用する）
  - `tapping-term-ms`満了 → `HOLD`（タイマー確定。ただし5.9.4の先行plain抑止および5.9.5のpositional制約を適用する）
  - 捕捉した他キーのpress → 未確定のまま継続（ただし5.9.6の3キーコンボ優先・猶予中割り込みを除く）
- **`"tap-preferred"`**:
  - hold-tap自身のrelease → `TAP`
  - `tapping-term-ms`満了 → `HOLD`（タイマー確定。ただし5.9.4・5.9.5・5.9.6の制約を適用する）
  - 捕捉した他キーのpress／release → 未確定のまま継続

`tapping-term-ms`はper-keyの0でアクティブ配列またはglobal値（既定200 ms）を継承する。

決着時の処理は次のとおりとする。

- **TAP決着**: hold資格を外して`undecided_ht`を解除し、捕捉していたイベント列を
  元の押下／解放時刻を保ったままZMKのイベント配送経路（`ZMK_EVENT_RAISE_AT`）へ
  順に再送出する。hold-tap自身のreleaseが契機の場合は、再送出後にそのrelease自身を
  下流へ通過させ、通常のcombo・交差ロールオーバー・Postfix判定へ合流させる。
- **HOLD決着**: 5.9.7の出力順序に従い先行plainかなを確定してから`hold-behavior`を
  pressし、trackerを`TRK_HOLD`へ遷移させて`undecided_ht`を解除したうえで、捕捉して
  いたイベント列を`ZMK_EVENT_RAISE_AT`で順に再送出する。

#### 5.9.2 quick tap

ZMK標準のhold-tapと同様に、直前の非修飾tap記録（`last_tapped`）の**押下時刻**を
基準として判定する。直前のtapが**同一の物理position**であり、かつ
`今回押下時刻 - last_tapped.押下時刻 < quick-tap-ms`であれば、即座にtapへ固定する。

間に別キーのtapを挟んだ場合は`last_tapped`のpositionが更新されるためquick tapは
発火しない。また、holdへ確定（`TRK_HOLD`）したキーの押下および解放は`last_tapped`
を更新しない（`Cmd+C → Cmd+V`などの連続ショートカットを阻害しないため）。

per-keyの0はglobal継承（既定0＝無効）、1 msは非0 globalを個別に実質無効化する
指定として扱う。

#### 5.9.3 prior idle

ZMK標準と同様に、直前の非修飾tap記録（`last_tapped`）の**押下時刻**とhold-tapキー
自身の押下時刻との差が`require-prior-idle-ms`未満なら、即座にtapへ固定する。

`last_tapped`は次の操作で更新する。

1. 通常（非hold-tap）文字キーの押下（押下時刻を記録）
2. hold-tap文字キーのtap確定（元の押下時刻を記録）
3. 親指単独tapの出力（親指の押下時刻を記録）
4. 修飾キー以外のkeycode press（現在の`last_tapped`より厳密に新しい時刻の場合のみ記録し、同一時刻のローマ字展開で`position`を上書きしない）

同じpositionの直前tapも対象とする。hold確定した修飾キーや明示的modifier keycode
では更新しない。per-keyの0はglobal継承（既定0＝無効）、1 msは非0 globalを個別に
実質無効化する指定として扱う。

#### 5.9.4 prior plain blocker

先行するplain文字が物理的に押されている途中でhold-tap文字が押された場合、その
hold-tapは`tapping-term-ms`満了だけでは単独holdへ昇格しない。先行plainの物理
release後に、他の条件を満たせばholdへ進める。

先行plainと後続hold-tapが登録済み文字comboを作る場合、先行plainはhold-tapより
前に押されているためそのreleaseは捕捉されずエンジンへ直接届く。release時は次の
ように解決する。

- 交差解放ロールオーバー規則（5.2.2）により逐次打鍵と判定された場合: 先行plainを
  単独面で確定し、後続hold-tapは未確定のまま継続する
- 同時打鍵候補の場合: `hold-after-partner-release-ms`の猶予を適用する。`"balanced"`
  では`先行plain release + hold-after-partner-release-ms`（1 ms以下なら即確定）、
  `"tap-preferred"`では`max(HT押下 + tapping-term-ms, 先行plain release + hold-after-partner-release-ms)`
  をdeadlineとする。猶予内にhold-tapがreleaseされればcomboを出力し、猶予が満了すれ
  ば先行plainをかなとしてcommitしてからhold bindingをpressする

先行文字へmodifierを遡及適用しない。

#### 5.9.5 positional hold-tap（`hold-trigger-key-positions` / `hold-trigger-on-release`）

ZMK標準のpositional hold-tapと同じ意味論でhold許可を判定する。`flavor`判定が
未確定以外（`TAP` / `HOLD_INTERRUPT` / `HOLD_TIMER`）を返したときに適用する。

1. `hold-trigger-key-positions`が空の場合: 制限なし
2. 未確定中に他キーが押されていない（単独hold）場合: 制限なし
3. 最初に捕捉された他キーの押下position（`first_other_pressed_pos`）が
   `hold-trigger-key-positions`に含まれる場合: hold許可
4. 含まれない場合:
   - 実効`hold-trigger-on-release`が`false`なら`TAP`へ強制する
   - 実効`hold-trigger-on-release`が`true`なら:
     - 捕捉した他キーのrelease（`first_other_released_pos`）がまだない場合:
       `HOLD_INTERRUPT`は未確定へ戻して解放を待つ。`HOLD_TIMER`および`TAP`はそのまま
       維持する（同手複数修飾の単独長押し等を許可する）
     - `first_other_released_pos`が`hold-trigger-key-positions`に含まれる場合:
       hold許可（同手multi-mod `A(LGUI)↓ → D(LSHFT)↓ → I(右手)↓ → I↑`等を許可する）
     - 含まれない場合: `TAP`へ強制する

DTSのboolean仕様上、実効`hold-trigger-on-release`は
`per-keyのhold-trigger-on-release || アクティブ配列のdefault-hold-trigger-on-release || &cdis_configのdefault-hold-trigger-on-release`
とする。

#### 5.9.6 Chordisコンボ・親指競合の猶予（`hold-after-partner-release-ms`）

未確定hold-tap中に最初の他キー`K`が捕捉されたとき、アクティブレイヤーを`&trans`
透過しつつ走査して`K`の実効bindingを調べ、Chordis競合相手
（`partner_is_combo_ambiguous`）であるかを判定する。

1. `K`がChordis文字キーであり、`K`の押下時刻がhold-tapの`combo-timeout-ms`窓内かつ
   `combo-max-gap-ms`以内であって、両者が登録済み2キーcomboまたは3キーcombo／
   potential chainを構成する → 競合あり
2. `K`がChordis親指キーであり、`Kの押下時刻 - HT押下時刻 < timeout-ms` → 競合あり
   （Postfix親指シフトと競合）
3. 上記以外（非コンボ文字、ギャップ超過、`timeout-ms`以降の親指、外部binding、
   その他のChordis behavior） → 競合なし

競合ありの場合の動作は次のとおりとする。

- **`"balanced"`で`HOLD_INTERRUPT`（捕捉キーのrelease）がpositional判定を通過した
  とき**: 即座にhold確定せず、`Kのrelease時刻 + hold-after-partner-release-ms`まで
  猶予タイマー（`hold_commit_timer`）を待つ（`tapping-term-ms`を下限にしない）。
  `hold-after-partner-release-ms <= 1`の場合は猶予0 msで即hold確定する。
  - 猶予内にhold-tap自身がreleaseされればTAP決着→再送出によりcomboまたはPostfix
    シフトを出力する
  - 猶予中にコンボを構成しない別キーのpressが到着した場合は、修飾継続意図が明確と
    みなし即座にHOLD決着→再送出する
  - 猶予満了までhold-tapが押され続けていればHOLD決着→再送出する
- **`"tap-preferred"`で競合相手がreleaseされたとき**: `tapping-term-ms`境界付近の
  解放揺れを吸収するため、`max(HT押下 + tapping-term-ms, Kのrelease時刻 + hold-after-partner-release-ms)`
  まで待つ。

また、既に1つの文字キー`K1`が捕捉済みの状態で2つ目の文字キー`K2`が押され、
`(HT, K1, K2)`がコンボ窓内で直接3キーcomboまたはchain comboを成立させる場合は、
3キーcomboを優先してhold-tapを即座にTAP決着・再送出する。

#### 5.9.7 hold確定時の出力順序とリプレイ

- hold-tapより前に押されたplain文字は、hold bindingのpressより前にかなとして
  commitする
- hold-tapより後に押され捕捉されていたイベント列は、hold bindingのpress後に
  `ZMK_EVENT_RAISE_AT`で順に下流リスナー（`behavior_hold_tap` → `combo` → `keymap`）
  へ再送出する
- 再送出はZMKの通常のアクティブレイヤーおよびbehavior解決を通るため、以下が成立する
  - 修飾キーhold中のChordis文字キー・親指キーはdefault layerへpassthroughされる
  - 非Chordisキー（`&kp ENTER`等）はhold修飾が掛かった状態でそのまま実行される
  - レイヤーhold（`&mo`等）ではdefault layerではなく新しく有効化されたレイヤーの
    bindingが実行される
  - 押下と解放が独立して再送出されるため、`tapping-term-ms`前から押し続けた相手キー
    も物理releaseまで押下状態とリピートを維持する
  - 捕捉列に別のhold-tap文字キーが含まれる場合、再送出先でそれが次の`undecided_ht`
    となり、後続の捕捉イベントを連鎖的に再捕捉して解決する

#### 5.9.8 behavior失敗

- hold bindingのpressが失敗した場合、そのhold-tapキーを抑止し、残るplain文字を
  かなとして回収する
- hold bindingのreleaseが失敗した場合、hold状態を失わず10 ms間隔で最大100回
  （約1000 ms）までreleaseを再試行する。上限に達しても成功しない場合は、永久ロック
  アウトを防ぐためエラーを記録してそのhold trackerを放棄し、待機中の遷移を再評価
  する
- 親指tap、default-layer replay、passthrough bindingのreleaseが失敗した場合、
  bindingとeventを保持して10 ms間隔で最大100回（約1000 ms）まで再試行する。再試行
  中は新しいChordis pressとengine flushを抑止し、解放できていないmodifierやlayerの
  影響下へかなを出力しない。上限に達しても成功しない場合は、永久ロックアウトを防ぐ
  ためエラーを記録して該当スロットを放棄し、通常処理へ復帰する

> **NICOLAとの差分:** 文字キーのhold-tap、イベントキャプチャ＆リプレイ、
> `balanced`/`tap-preferred`、positional制約、quick tapおよびprior idleはChordis
> 固有の拡張である。

### 5.10 親指単独打鍵

親指が文字シフトに使われず（`used == false`）に押して離された場合、または5.7の
複数親指重なり・5.4/5.6の逐次・再配分判定により単独打鍵と確定した場合、その物理
親指に保存されたtap bindingをinvokeする。

親指tap bindingは`&kp SPACE`に限定しない。任意の1-parameter behaviorを設定できる。

> **NICOLAとの差分:** NICOLAは共用型親指の組合せを限定する。Chordisはカスタム
> キーボード用途を優先し、任意のtap bindingを許可する。

## 6. アクセシビリティ対応

### 6.1 緩慢な打鍵

親指を先に押した場合、Chordisは`timeout-ms`で親指を失効させない。親指が物理的に
押されている間は、後から来た文字をシフトできる。

ただし、release event消失から回復するため、文字入力のない`THUMB_HELD`は
`thumb-watchdog-ms`で失効する。既定値は5000 ms、設定範囲は1000〜60000 msである。
文字activityがあれば期限を更新する。失効後も物理親指を押し続けていた場合、
一度離して再押下する必要がある。

このwatchdogはNICOLAの規定ではなく、release event欠落から復旧するためのChordis
固有の安全境界である。

### 6.2 一本指操作

「親指をtapして離し、その後に文字を押す」操作をシフト打鍵として認める
sticky-thumb modeは実装しない。一本指入力を必要とする場合は、ZMKの別behavior
または将来の拡張が必要である。

> **NICOLAとの差分:** NICOLA第6章が示す一本指対応は、Chordisの現行仕様には
> 含まれない。

---

## 解説

## 1. 制定の目的

Chordisの目的は、OS側へ特殊なかな配列を要求せず、ZMKキーボード上で複数の
日本語同時打鍵方式を利用できるようにすることである。

主な設計目標は次のとおりである。

1. NICOLAのPrefix、Postfixおよび時間比較を扱う
2. 薙刀式などの文字キー同士のcomboを扱う
3. split/unibodyを問わずpositionに依存しない
4. home-row modifierと日本語comboを同じ文字キー上で両立する
5. OS標準のローマ字IMEへHIDイベントだけで出力する
6. Chord Input modeと英数shortcutを共存させる

## 2. NICOLAからの主要な変更理由

### 2.1 配列の一般化

NICOLA固定配列だけでなく複数の日本語配列を同じエンジンで扱うため、文字面と
物理位置をbehavior設定へ分離した。

### 2.2 文字コンボ

薙刀式の拗音、濁音および3キー入力には、文字キー同士の同時判定が必要である。
時間窓だけでは3キー入力が厳しく、窓を広げると単打遅延が増えるため、combo
candidateに限って物理hold/releaseを意思表示として採用した。

### 2.3 親指シフト方式の二モード化（`oneshot` / `continuous`）

NICOLA本来の同時打鍵（1文字使い切り・S5保留・親指→文字→親指の再配分・左右親指の
独立処理）と、薙刀式などのセンターシフト／SandS（親指押しっぱなしによる連続シフト
と低遅延出力）は前提とする入力モデルが異なるため、`thumb-shift-mode`で明示的に
切り替えられるようにした。NICOLAプリセットは`"oneshot"`、薙刀式プリセットは
`"continuous"`を既定とする。

### 2.4 release後Postfixの拡張

通常文字ではreleaseを即時確定にせず、判定時間内の後追い親指を受理する。短い
tapでもPostfix入力を成立させやすくするためのChordis固有の選択である。

### 2.5 hold-tap統合

通常のZMK hold-tapでChordis文字behaviorを外側から包むと、文字comboのidentity、
release順、先行文字へのmodifier遡及を正しく管理できない。そのため、独立した
hold-tap behaviorを追加するのではなく、`zmk,behavior-chord-input`自体に任意の
hold機能を持たせ、tap/hold判定を文字trackerへ統合した。

### 2.6 ローマ字出力

HIDに任意Unicodeを直接送る標準手段がなく、JISかなkeycodeはOS設定へ依存する。
Chordisは移植性を優先してローマ字HID列を採用する。

## 3. 規格の要件

Chordisの実装は次を満たすものとする。

1. 同じ入力event列と設定から決定的な出力を得る
2. pressとreleaseを同じbindingへ対応付け、stuck keyを避ける
3. buffer済み入力へ後発modifierを遡及適用しない
4. tracker格納slotではなく押下時刻とpositionで論理順を決める
5. combo pairおよびbuffer済みinteractionのidentityを解決まで固定する
6. タイマー、通常eventおよびflushの状態変更を排他する
7. 資源不足やbehavior失敗時に、可能な入力を安全に回収する
8. split transportのrelease欠落から有限時間で回復する
9. 設定上限超過を黙って切り捨てず、build時または実行時に明示的に失敗させる

---

## 参考: Chordis実装方式

## 1. 概要

ChordisはZMK behavior callbackから共有singleton engineを操作する。

- 文字behavior: 文字press/releaseと任意hold設定を通知
- 親指behavior: shift種別、tap binding、press/releaseを通知
- toggle behavior: layerとIMEを同期し、OFF時にengineをflush
- passthrough behavior: 外部binding境界を作り、default layerをinvoke
- passthrough-word: 一時ASCII modeとIME切替を管理

## 2. 特徴

- 最大4 shift、5面
- position別tracker
- 2キー、直接3キーおよび3キーchain combo
- 文字キー内蔵hold-tap
- default-layer passthrough
- layerとIMEの明示的ON/OFF
- module内passthrough状態のreference count
- Zephyr delayable workによるtimer
- mutexによるengine状態の排他

## 3. キーの種類

| Chordis上の種類 | 同時打鍵 | repeat | 主な例 |
|---|---:|---:|---|
| 親指／シフトキー | あり | なし | `&cdis_nc_thumb_l`, `&cdis_ng_thumb_l` 等 |
| 通常文字キー | 親指とあり | なし | NICOLA文字 |
| combo candidate | 親指・文字とあり | なし | 薙刀式の文字 |
| hold-tap文字キー | 親指・文字・hold判定 | hold先に依存 | home-row modifier |
| 直接キー | なし | ZMK behaviorに依存 | layer上の通常binding |
| passthrough key | Chordis判定を迂回 | default bindingに依存 | modifier中の英数キー |

> **NICOLAとの差分:** NICOLA参考実装は文字キーのrepeatを規定するが、Chordisの
> かな出力はtap列でありrepeatしない。

## 4. コードと出力

### 4.1 かなコード

`KANA_NONE`以上`CDIS_RAW_KEYCODE_THRESHOLD`未満をかなIDとして扱う。かなIDは
romaji tableのindexである。

### 4.2 raw keycode

threshold以上の値をZMK encoded keycodeとして扱う。

### 4.3 出力順序

romajiを構成する各keycodeについて、pressの直後にreleaseをraiseする。複数eventは
同期的に処理し、文字列順を維持する。

ChordisはNICOLA参考実装の同時打鍵markerを送らない。かなまたはkeycodeへ解決した
結果だけをHIDへ送る。

> **NICOLAとの差分:** NICOLA参考実装のmarker方式は、入力modeを受信側で選べる
> よう元のON/OFF codeを保持する。ChordisはChord Input layerでmodeを分離し、
> firmware内で文字へ解決するためmarkerを使用しない。

## 5. 状態機械

主要状態は次の5つである。

| 状態 | 意味 |
|---|---|
| `IDLE` | 未確定入力なし |
| `CHAR_WAIT` | 文字、comboまたはhold-tapを保留中 |
| `CHAR_THUMB_WAIT` | 文字先行で親指が到着し、距離比較または逐次判定待ち |
| `THUMB_HELD` | 論理active親指が有効 |
| `THUMB_CHAR_WAIT` | 親指先行でcombo candidate文字を保留中 |

物理文字held setと物理親指held setは、論理状態とは別に管理する。

### 5.1 主要遷移

| 現在状態 | event | 処理 | 次状態 |
|---|---|---|---|
| `IDLE` | 文字ON | trackerを作りPostfix待ちを開始 | `CHAR_WAIT` |
| `IDLE` | 親指ON | 親指をactiveにしてwatchdog開始 | `THUMB_HELD` |
| `CHAR_WAIT` | 親指ON、判定窓内 | 文字と親指を固定して距離／逐次判定待ち | `CHAR_THUMB_WAIT` |
| `CHAR_WAIT` | 親指ON、判定窓外 | 保留文字を単独commitし、新しい親指episodeを開始 | `THUMB_HELD` |
| `CHAR_WAIT` | 文字ON | combo／chainを探索。なければ先行plainをcommit | `CHAR_WAIT` |
| `CHAR_WAIT` | timeout | 通常文字を単独commit。held candidate／HTは待機継続 | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `CHAR_THUMB_WAIT` | 2つ目の文字ON | shifted comboを優先し、なければ`d1`/`d2`で配分 | `CHAR_WAIT`、`THUMB_CHAR_WAIT`、`THUMB_HELD`または`IDLE` |
| `CHAR_THUMB_WAIT` | 別親指ON | 保留文字を固定シフト面で確定し、新親指を開始 | `THUMB_HELD` |
| `CHAR_THUMB_WAIT` | 対象文字OFF | `t1`/`t2`で逐次打鍵を判定 | `CHAR_THUMB_WAIT`または`THUMB_HELD` |
| `CHAR_THUMB_WAIT` | 対象親指OFF | 固定済みシフト面で文字をcommit（`oneshot`は親指を消費済み化） | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `CHAR_THUMB_WAIT` | timeout | 固定済みシフト面で文字をcommit（`oneshot`は親指を消費済み化） | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `THUMB_HELD` | 通常文字ON | `continuous`は即時出力、`oneshot`は`THUMB_CHAR_WAIT`へ保留 | `THUMB_HELD`または`THUMB_CHAR_WAIT` |
| `THUMB_HELD` | combo candidate ON | activeシフトを固定してcombo相手待ち | `THUMB_CHAR_WAIT` |
| `THUMB_HELD` | 別親指ON | active親指が未使用ならtap出力して使用済み化し、新親指をactiveへ | `THUMB_HELD` |
| `THUMB_HELD` | 親指OFF | その親指が未使用ならtap出力。残存する有効親指があれば昇格 | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `THUMB_HELD` | watchdog | held親指情報を失効 | `IDLE` |
| `THUMB_CHAR_WAIT` | 2つ目の文字ON | shifted combo優先。不成立時は`continuous`で両文字シフト出力、`oneshot`で先行シフト確定＋親指消費＋2文字目を`CHAR_WAIT` | `THUMB_HELD`、`CHAR_WAIT`または`IDLE` |
| `THUMB_CHAR_WAIT` | 別親指ON | `oneshot`は5.6の処理B（`t1`/`t2`比較）、`continuous`は保留文字を確定し新親指をactiveへ | `CHAR_THUMB_WAIT`または`THUMB_HELD` |
| `THUMB_CHAR_WAIT` | 対象文字OFF | 固定済みシフト面で文字をcommit（`oneshot`は親指を消費済み化） | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `THUMB_CHAR_WAIT` | 対象親指OFF | `oneshot`かつ`t1 < timeout-ms`時は5.4対称逐次判定。同時ならシフト確定 | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |
| `THUMB_CHAR_WAIT` | timeout | 固定済みシフト面で文字をcommit（`oneshot`は親指を消費済み化） | `IDLE`、`CHAR_WAIT`または`THUMB_HELD` |

buffer済みinteractionをreleaseで解決するときは、そのinteractionへ参加している
positionのtrackerだけを対象とする。並存するhold-tap sidecarなど、無関係なtracker
のreleaseによってbuffer済みinteractionを確定、破棄または別文字へ置換しては
ならない。

`CHAR_THUMB_WAIT`と`THUMB_CHAR_WAIT`は、開始時に対象文字のpositionとシフト面を
固定する。2つ目の文字ON、対象文字OFF、active親指OFF、timeoutおよびflushの
いずれで解決する場合も、同じpositionのtrackerを使用する。

未確定文字がなくなった時点で有効な物理親指（`continuous`ではheld、`oneshot`では
未消費かつheld）が残っていれば、論理状態は`IDLE`ではなく`THUMB_HELD`とする。
`oneshot`で消費済みの親指だけが物理的に残っている場合は`IDLE`とする。

## 6. タイマーと設定値

### 6.1 同時打鍵timer

`timeout-ms`を通常文字のPostfix待ち、`CHAR_THUMB_WAIT`の次event待ちに使う。
combo candidateの相手待ちは独立した`combo-timeout-ms`を使い、満了後はheldでも
combo相手を受け付けない。

### 6.2 親指watchdog

`THUMB_HELD`中に`thumb-watchdog-ms`の間、文字activityがなければ、すべての
記憶済み親指を失効させ`IDLE`へ戻る。既定値は5000 msであり、通常releaseは
watchdogをcancelする。

### 6.3 hold-tap timer

未確定hold-tapの`tapping-term-ms`満了と、競合相手release時の`hold-after-partner-release-ms`
猶予（`hold_commit_timer`）を管理する。いずれのdeadlineも入力eventのtimestampを
基準とし、work queueへの到着やcallback実行の遅延によって判定窓を延長しない。

### 6.4 設定の継承

配列単位で上書き可能な設定項目（`thumb-shift-mode`、`timeout-ms`、`sequential-ratio-threshold`、`sequential-min-overlap-ms`、`thumb-watchdog-ms`、`combo-timeout-ms`、`combo-max-gap-ms`、`combo-sequential-ratio-threshold`、`combo-sequential-min-overlap-ms`、`combo-commit-mode`、`default-combo-match-mode` および hold-tap 既定値群）は次の順に解決する。

1. per-keyの明示値（hold-tap項目のみ: 数値の非0値、`flavor`の`"inherit"`以外）
2. アクティブ配列（`zmk,chord-input-layout`）の明示値
3. `&cdis_config`のglobal値
4. engine fallback

`hold-trigger-on-release`はDTS booleanの制約上、`per-key || layout || global`（いずれかが`true`なら有効）として解決する。

fallbackは次のとおりである。

| 項目 | fallback |
|---|---:|
| flavor | `"balanced"` |
| hold-trigger-on-release | `false` |
| tapping term | 200 ms |
| quick tap | 0（無効） |
| require prior idle | 0（無効） |
| partner release grace | 30 ms |

設定値は絶対的な許容範囲だけをbuild時に検証する。相互の大小関係は強制しない。

## 7. Layer と入力ソース（IME）

### 7.1 入力ソース定義（`zmk,chord-input-source`）と接続先プロファイル（`zmk,chord-input-profile`）

Chordis は OS の入力ソース（英数、日本語、韓国語等）とキーボード側レイヤー・OS 切替キーコードの対応を、名前付きの Devicetree ノード（`compatible = "zmk,chord-input-source"`）としてプロファイルごとに最大 16 件まで定義する。

各 `zmk,chord-input-source` ノードは次のプロパティを持つ。

- `source-id`（必須、`0..=254`）: 入力ソースを識別する数値 ID。`0` を基準の英数／デフォルト入力ソースとする（`auto-off` や `&cdis_pt_word` の基準参照先）。`1..=254` はすべて対等に扱う。`0xFF`（未マップ予約値）・同一プロファイル内での重複 `source-id`・上限超過はビルドエラーとする。
- `layer`（任意、既定 `0`）: 対応するキーボードレイヤー番号。`0` は default layer を意味し、non-default layer（`> 0`）を指定した場合はレイヤー数未満であることをビルド時に検証する。複数の `source-id` が同一レイヤーを共有してもよい。
- `keycode`（必須）: `&cdis_src` 押下時に OS へ送出する単一の ZMK encoded keycode（例: `LANG2`, `LANG1`, `INT4`, `INT5`, `LC(LS(K))`）。書き忘れ防止のため省略不可とし、OS 切替キーを送出しない場合は明示的に `0`（または `NONE`）を指定する。

接続先（USB または BLE プロファイル `0..15`）ごとに入力ソース定義や既定レイヤー抑止状態を分けたい場合、または同一接続先で複数の入力ソースリスト（例: Mac 用・Windows 用・配列別）を動的に切り替えたい場合は、`compatible = "zmk,chord-input-profile"` ノード（最大 8 件）の子ノードとして `zmk,chord-input-source` を配置する。

- `profile-id`（任意、`0..=254`）: プロファイルを識別する数値 ID（`&cdis_prof` や外部ホスト同期の指定対象）。省略時は DT インスタンス順の連番（`0, 1, ...`）を自動付与する。`0xFF`（未指定／既定リセット予約値）またはプロファイル間での重複 `profile-id` はビルドエラーとする。
- `label`（任意、UTF-8 文字列、最大 24 byte）: プロファイルの表示名（外部ホスト同期のメニュー表示や優先プロファイル指定に使用）。省略時は空文字列とし、24 byte を超える場合はビルドエラーとする。
- `endpoints`（任意）: このプロファイルを**既定プロファイル**として適用する接続先 ID（`CDIS_EP_USB` = `0x00`、`CDIS_EP_BLE(n)` = `0x10 + n`、`0 <= n < 16`）の配列。複数接続先で同一プロファイルを共有できる。省略した場合は既定（フォールバック）プロファイルとなる。
- `suppress-layer-default`（任意、boolean、既定 `false`）: このプロファイルが既定適用される接続先の起動時および切断リセット時の `suppress_layer` 初期値。`true` の場合、デフォルトではソースレイヤーを有効化せず通常配列モードとして動作する。

プロファイル解決と検証規則は次のとおりとする。

1. `zmk,chord-input-profile` の子ではない `zmk,chord-input-source` ノード群は、後方互換のため既定（フォールバック）プロファイル（`profile-id = 0`、`label = ""`、`suppress-layer-default = false`）として扱う。
2. 各エンドポイントスロット（USB および BLE `0..15`）は RAM 上に独立した `profile_override` を持つ。`profile_override` が設定されている場合はそのプロファイルを優先使用し、未設定の場合はそのエンドポイントを `endpoints` に含むプロファイル、次いで既定（フォールバック）プロファイルを使用する。いずれも存在しない場合は空プロファイル（`profile_id = 0xFF`、`layer > 0` 定義 0 件、自動 `layer_suppressed = true`）として扱う。
3. 同一エンドポイントが複数の `zmk,chord-input-profile` に重複指定された場合、既定プロファイル（`endpoints` 省略プロファイルまたはトップレベル `zmk,chord-input-source` 群）が複数存在する場合、無効なエンドポイント ID、無効・重複 `profile-id`、`label` 24 byte 超過、またはプロファイル総数上限（8 件）超過はいずれもビルドエラーとする。
4. 接続先プロファイルおよび動的プロファイル切替は外部ホスト同期（`CONFIG_ZMK_CHORDIS_HOST_SYNC`）の有無にかかわらず機能する。`&cdis_src`、`&cdis_layer`、`&cdis_prof`、`&cdis_pt_word`（`ime-keycode` / `ime-restore-keycode` 省略時）および `auto-off-keys`（`auto-off-ime-keycode` 省略時）はいずれも現在アクティブなエンドポイントの有効プロファイルを参照する。

### 7.2 ローカル入力ソース切替（`&cdis_src`）

`&cdis_src <source_id>` は現在アクティブなエンドポイントの有効プロファイルに登録された入力ソースへ冪等に切り替える単一の behavior である。押下時は次の順に処理する。

1. binding release 再試行が待機中であれば `-EAGAIN` を返して延期する（現在のレイヤーや `&cdis_pt_word` 状態は維持する）。
2. 現在 active な non-default ソースレイヤーがあれば engine を flush する（flush に失敗した場合はレイヤーを変更せずエラーを返す）。
3. 待機中の遅延切替（`pending_off` / `pending_next_layer`）をクリアし、`&cdis_pt_word` が active であればサイレント解除する。
4. 実効レイヤー抑止中（`suppress_layer == true` または有効プロファイルに `layer > 0` の定義がない）でない場合、現在 active なソースレイヤーと切替先 `layer` が異なれば旧レイヤーを deactivate し、切替先 `layer > 0` であれば activate する。実効レイヤー抑止中の場合は開いているソースレイヤーのみを閉じ、新レイヤーは開かない。他の active layer（一時レイヤー等）は変更しない。
5. 論理 `current_source_id` を切替先 `source-id` へ更新・通知し、`keycode != 0` であれば tap する。同じ操作を繰り返しても対象ソースの状態を維持する。
6. 外部ホスト同期が有効かつ現在スロットが `helper_known == true` の場合、7.5 のオンデマンド生存確認（`EVT(SYNC_REQ)` 送信および未到達タイマー開始）を行う。

### 7.3 ローカルレイヤー有効／無効切替（`&cdis_layer`）

`&cdis_layer <mode>` は接続先（USB / BLE プロファイル）ごとに RAM 上で保持する `suppress_layer`（Chordis ソースレイヤー有効／通常配列モード）をキーボード単体で切り替える behavior である。

- `CDIS_LAYER_TOGGLE`（`0`）: 現在接続先の `suppress_layer` を反転する
- `CDIS_LAYER_ENABLE`（`1`）: `suppress_layer = false`（ソースレイヤー有効）
- `CDIS_LAYER_DISABLE`（`2`）: `suppress_layer = true`（通常配列モード／ソースレイヤー抑止）

押下時は次の順に処理する。

1. binding release 再試行が待機中であれば `-EAGAIN` を返して延期する。
2. 現在 active な non-default ソースレイヤーがあれば engine を flush する（flush に失敗した場合は状態を変更せずエラーを返す）。
3. 待機中の遅延切替（`pending_off`）をクリアし、`&cdis_pt_word` が active であればサイレント解除する。
4. 現在接続先の `suppress_layer` を新値へ更新する（OS 切替 `keycode` は送信せず、論理 `current_source_id` は維持する）。
   - `suppress_layer == true` になった場合：開いているソースレイヤーがあれば deactivate する。
   - `suppress_layer == false` になった場合：有効プロファイルに `layer > 0` の定義があり、かつ現在の `current_source_id` が `layer > 0` へマップされていれば、そのレイヤーを即座に activate する。
5. 状態変化があれば 7.6 の `zmk_chordis_state_changed` を発行する。
6. 外部ホスト同期が有効かつ現在スロットが `helper_known == true` の場合、7.5 に従いホストへ `EVT(SYNC_REQ | LAYER_MODE_CHANGED)` を送信して bridge 側 UI へ即時反映させ、オンデマンド未到達タイマーを開始する。

### 7.4 ローカルプロファイル切替（`&cdis_prof`）

`&cdis_prof <arg>` は現在アクティブな接続先（USB / BLE プロファイルいずれでも可）の有効な入力ソースプロファイル（ソースリスト）をキーボード単体で動的に切り替える behavior である。

- `0..=254`: 指定した `profile-id` のプロファイルへ直接切り替える（未登録 ID の場合は状態を変更せずエラーを記録する）
- `CDIS_PROF_NEXT`（`0x100`）: 登録済みプロファイル一覧の次へ循環切替する（登録数が 0〜1 件の場合は無変更）
- `CDIS_PROF_PREV`（`0x101`）: 登録済みプロファイル一覧の前へ循環切替する（登録数が 0〜1 件の場合は無変更）
- `CDIS_PROF_RESET`（`0x102`）: 現在スロットの `profile_override` を解除し、現在エンドポイントの DT 既定プロファイルへ復帰する

押下時は次の順に処理する。

1. binding release 再試行が待機中であれば `-EAGAIN` を返して延期する。
2. 現在 active な non-default ソースレイヤーがあれば engine を flush する（flush に失敗した場合は状態を変更せずエラーを返す）。
3. 待機中の遅延切替（`pending_off`）をクリアし、`&cdis_pt_word` が active であればサイレント解除する。
4. 現在接続先スロットの `profile_override` を切替先へ更新する。**現在の `suppress_layer` および論理 `current_source_id` は維持し、OS 切替 `keycode` は送信しない**（プロファイル切替はソースリスト差し替えに専念し、`suppress_layer` と直交させる）。
5. 新プロファイルに対して現在の `current_source_id` のレイヤーを再評価する。実効レイヤー抑止中（`suppress_layer == true` または新プロファイルに `layer > 0` の定義が 0 件）なら開いているソースレイヤーのみを閉じ、非抑止中なら新プロファイル上の対応 `layer`（未登録または `0` は default layer）へ即座に切り替える。
6. 状態変化があれば 7.6 の `zmk_chordis_state_changed` を発行する。
7. 外部ホスト同期が有効かつ現在スロットが `helper_known == true` の場合、7.5 に従いホストへ `EVT(SYNC_REQ, flags2 = PROFILE_CHANGED)` を送信して bridge 側 UI へ即時反映させ、オンデマンド未到達タイマーを開始する。

### 7.5 IME同期の限界と外部ホスト同期

標準の HID キーボード経路では、OS や application が独自に IME 状態を変えてもキーボードへその状態を通知する手段はない。外部ホスト同期を使用しない場合、Chord Input layer と IME がずれたら `&cdis_src <source_id>` で再同期する。

オプトインのホスト入力ソース同期拡張（プロトコル v4、20 byte 固定バイナリ、通信方式とプロトコル詳細は [host-ime-sync-spec.md](host-ime-sync-spec.md) を参照）を有効にした場合、Chordis は外部ホストからの数値入力ソース ID（`source_id`: `0..=254` または未マップ `0xFF`）、レイヤー抑止指定（`suppress_layer`）、プロファイル切替要求（`CMD_SET_PROFILE`）、およびプロファイル一覧照会（`CMD_GET_PROFILE`）を次の規則で受け入れ、あわせてキーボードからの自発通知（`EVT`）による対等双方向同期とオンデマンド未到達検知を行う。

1. **入力ソース定義の共有と未設定時の自動 disable**: 外部ホスト同期は現在アクティブなエンドポイントの有効プロファイル（`zmk,chord-input-profile` または既定の `zmk,chord-input-source`）の `(source_id, layer)` テーブルを `&cdis_src` と共通に参照する。有効プロファイルに non-default layer（`> 0`）へマップされたソースが 1 件もない場合（モジュールを組み込んだだけの未設定ビルドや、通常配列での単体利用）はビルドエラーにせず、レイヤー自動連動を自動で無効（`layer_suppressed = true`、数値 `source_id` / `ime_on` 同期・`auto-off-keys`・ZMK イベント通知のみ動作）とする。一方、`source-id` の重複・`0xFF`・レイヤー範囲外・16 件超過・エンドポイント重複・`profile-id` 重複といった明らかな定義矛盾はビルドエラーとする。論理 `ime_on` は `source_id != 0 && source_id != 0xFF` として定義する。
2. **IME keycode 非送信**: 外部同期由来のソース切替、`suppress_layer` の切替、およびプロファイル切替では `keycode`（`LANG1`/`LANG2` 等）を送信せず、レイヤーと内部状態のみを更新する。
3. **外部同期と `suppress_layer`・プロファイル（対等双方向同期）**:
   - ホストは常に現在の OS 入力ソースに対応する数値 `source_id` を通知し、レイヤー抑止指定（`suppress_layer`）は独立したフラグとして伝える。
   - `!suppress_layer` のとき、`source_id` に対応する現在有効プロファイルの登録 `layer`（未登録または `0xFF` は `0`）を切替先とする。
     - 現在 active なソースレイヤーと切替先が同じ場合: `HOST_SYNC` 由来の遅延切替が待機中であればキャンセルする（`AUTO_OFF` 由来の遅延 OFF はキャンセルしない）。
     - 現在 active なソースレイヤーがなく、切替先が non-default layer `L > 0` の場合: 即座に `L` を有効化する（`HOST_SYNC` 由来の遅延切替はキャンセルし、`AUTO_OFF` 由来の遅延 OFF は維持する）。
     - 現在 active なソースレイヤー `A > 0` から別レイヤー（default layer `0` または別ソースレイヤー `B > 0`）へ切り替える場合: 下記 4 の保護規則に従って即座または遅延で切り替える。
   - `suppress_layer == true` の場合、キーボードは真の `source_id`（および `ime_on`）をそのまま記憶・公開（API・イベント）しつつ、どのソースレイヤーも有効化しない。`suppress_layer` が `false → true` へ変化した時点でソースレイヤーが開いていれば、`keycode` を送らずにレイヤーを閉じる（下記 4 に従う）。`true → false` へ戻った時点で `source_id` にマップされた non-default layer があれば即座に有効化する。
   - 外部ホストからの `CMD_SET_PROFILE(profile_id)` は送信元スロットの `profile_override` を更新する（`0xFF` は既定リセット、未登録 ID は `ERR(BAD_ARG)`）。送信元がアクティブエンドポイントなら `suppress_layer` と論理 `source_id` を維持したまま新プロファイルのレイヤーへ遷移する（下記 4 の保護規則を適用）。
   - キーボード側 `&cdis_layer` / `&cdis_prof` による切替とホスト側 UI による切替は対等（Last-Writer-Wins）とし、`&cdis_layer` 押下時は `EVT(SYNC_REQ | LAYER_MODE_CHANGED)`、`&cdis_prof` 押下時は `EVT(SYNC_REQ, flags2 = PROFILE_CHANGED)` をホストへ送ってホスト UI へ即時反映する。
4. **外部同期によるソースレイヤー切替・解除の保護**:
   - `&cdis_pt_word` が active の間はレイヤー切替／解除を無視する（遅延実行時点で `pt_word` が active になっている場合もスキップする）。
   - explicit modifier 押下中、内蔵 hold-tap（`TRK_HOLD`）押下中、または binding release 再試行中は即座に切り替えず、すべてが解放されるまで遅延する（`HOST_SYNC` 由来 `pending_off` / `pending_next_layer`）。
   - 発火条件を満たした状態で文字キー・親指キー・passthrough キーの press が到着した場合は、work queue 実行を待たず同期的に切替先レイヤー（default layer `0` または新ソースレイヤー `B`）へ遷移してから、その切替先レイヤーの binding を実行する。
   - 確定時は、すでにホスト OS が別入力ソースへ移行している前提のため、未確定の文字 tracker と未使用の親指状態を出力せず破棄（タイマー停止・`IDLE` 復帰）してからレイヤーを切り替える。
5. **ローカル切替との整合およびオンデマンド未到達検知**:
   - `&cdis_src <source_id>` は待機中の遅延切替（原因を問わない）をクリアし、即座にローカル切替を行う。ただしアクティブスロットが実効 `layer_suppressed == true` の間は対象レイヤーを有効化せず、開いているソースレイヤーがあれば閉じたうえで論理 `source_id` 更新と `keycode` 送信のみを行う。
   - アクティブスロットが `helper_known == true` の状態で、**`&cdis_src` 押下**・**`&cdis_layer` 押下**・**`&cdis_prof` 押下**・**`helper_known == true` 接続先へのエンドポイント切替** のいずれかが発生したとき、キーボードはホストへ `EVT(SYNC_REQ)`（`&cdis_layer` 時は `LAYER_MODE_CHANGED`、`&cdis_prof` 時は `flags2 = PROFILE_CHANGED` も付与）を送信し、未到達タイマー（既定 500 ms、`CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS`）を開始する。
   - 期限内にアクティブホストから `CMD_SOURCE` を受信すればタイマーを解除して受信状態へ同期する。期限内に応答がなければホスト未到達と確定し、`helper_known = false` へフォールバックする：
     - **`&cdis_src` 起点**: `suppress_layer` を現在有効プロファイルの `suppress-layer-default` へリセットする。その結果 `suppress_layer == false` かつ直前に要求した `source_id` に `layer > 0` がマップされていればそのレイヤーを有効化し、`suppress_layer == true` なら開いているソースレイヤーを閉じる（上記 4 の保護規則を適用）。
     - **`&cdis_layer` 起点**: `helper_known = false` へ移行し、ユーザーが `&cdis_layer` で指定した新しい `suppress_layer` は巻き戻さずそのまま維持する。
     - **`&cdis_prof` 起点**: `helper_known = false` へ移行し、ユーザーが `&cdis_prof` で指定したプロファイル選択および現在の `suppress_layer` は巻き戻さずそのまま維持する。
     - **エンドポイント切替起点**: `profile_override` を解除し、`source_id = 0`、`suppress_layer = profile.suppress_layer_default` へリセットし、開いているソースレイヤーを閉じる（上記 4 の保護規則を適用）。
   - 外部ヘルパーが存在しないホストや停止時でもそのまま手動切替で動作する。
6. **複数ホストの状態管理と状態公開**: USB および各 BLE プロファイルごとに `{ helper_known, source_id, suppress_layer, profile_override }`（`profile_override` 初期値は未設定＝DT 既定、`suppress_layer` 初期値は該当接続先既定プロファイルの `suppress-layer-default`）を RAM 上に保持する。`helper_known` は有効な外部ソース通知（`CMD_SOURCE`）の受信で有効になり、状態照会（`CMD_QUERY` / `CMD_GET_PROFILE`）のみでは変化しない。非アクティブホストからの通知（`CMD_SOURCE` / `CMD_SET_PROFILE`）は記憶更新のみを行い現在のレイヤーおよびアクティブ状態は変えない。未特定送信元からの通知はスロットもレイヤーも変更しない。アクティブエンドポイント切替時は、アクティブプロファイルを切替先スロット（`profile_override` または DT 既定）へ更新し、待機中の未到達タイマーおよび `pending_off` をクリアし、`pt_word` をサイレント解除したうえで、切替先が `helper_known` なら記憶していた `{ source_id, suppress_layer, profile_override }` を 0 ms で反映しつつ `EVT(SYNC_REQ)` を送信し、未導入ホストなら安全のため開いているソースレイヤーを閉じて `source_id = 0` へリセットし、切替先スロットのローカル `suppress_layer` とプロファイルを反映する（保留入力は破棄、`keycode` は送らない）。USB 切断・BLE 切断・終了通知（`CMD_BYE`）の受信時は、待機中の未到達タイマーを解除し、該当スロットを `helper_known = false, source_id = 0, profile_override = 解除, suppress_layer = 既定プロファイルの suppress_layer_default` へリセットする。アクティブエンドポイントの状態が変化した場合は、7.6 に従い ZMK イベント（`zmk_chordis_state_changed`）を発行する。

### 7.6 状態公開と ZMK 状態変化イベント（`chordis_get_state()` / `zmk_chordis_state_changed`）

Chordis コア（`CONFIG_ZMK_CHORDIS_CORE`）は、LED・OLED・Prospector・外部モジュール等から現在の動作状態を観測できるよう、外部ホスト同期（`CONFIG_ZMK_CHORDIS_HOST_SYNC`）の有無にかかわらず統一状態スナップショット `struct chordis_state`（`<zmk-chordis/state.h>`）と ZMK イベント `zmk_chordis_state_changed`（`<zmk-chordis/events/state_changed.h>`）を公開する。

`struct chordis_state` は現在アクティブなエンドポイントに関する次の項目を保持する。

- `source_id`（`uint8_t`）: アクティブな論理入力ソース ID（`0..=254`、または未マップ `0xFF`）
- `active_layer`（`uint8_t`）: 現在有効な非デフォルトソースレイヤー番号（`0` = default layer、`1..=254` = アクティブなソースレイヤー）
- `endpoint`（`uint8_t`）: 現在のアクティブエンドポイント ID（`CDIS_EP_USB` = `0x00`、`CDIS_EP_BLE(0..15)` = `0x10..0x1F`、`CDIS_EP_UNKNOWN` = `0xFF`）
- `profile_id`（`uint8_t`）: 現在の有効プロファイル ID（`0..=254`、プロファイル未定義時は `CHORDIS_PROFILE_NONE` = `0xFF`）
- `ime_on`（`bool`）: `source_id != 0 && source_id != 0xFF`
- `layer_suppressed`（`bool`）: 実効レイヤー抑止中（スロットの `suppress_layer` または `no_source_layers`）
- `helper_known`（`bool`）: アクティブエンドポイントで外部ホスト同期ヘルパーが到達確認済みか（`CONFIG_ZMK_CHORDIS_HOST_SYNC` 無効時は常に `false`）
- `pt_word`（`bool`）: `&cdis_pt_word` がアクティブか
- `pending_off`（`bool`）: 修飾キー／hold-tap／release-retry 解放待ちの遅延切替または `auto-off` が待機中か
- `source_registered`（`bool`）: 現在の `source_id` が現在プロファイルに登録済みか（`0` は常に `true`、`0xFF` は常に `false`）
- `no_source_layers`（`bool`）: 現在プロファイルに `layer > 0` のソース定義が 0 件か

状態取得とイベント発行の規則は次のとおりとする。

1. **スナップショット取得**: `chordis_get_state(struct chordis_state *out)` は現在の統一状態スナップショットを返す。ウィジェット等の初期描画はこれを使用する。
2. **差分イベント発行**: `zmk_chordis_state_changed` は新しいスナップショット `state` と前回発行からの変化項目を示すビットマスク `changed`（`CHORDIS_STATE_CHANGED_SOURCE_ID` / `ACTIVE_LAYER` / `LAYER_SUPPRESSED` / `HELPER_KNOWN` / `PT_WORD` / `PENDING_OFF` / `ENDPOINT` / `PROFILE`）を運ぶ。
3. **トランザクション単位・同値抑止・ロック外発行**: `&cdis_src`・`&cdis_layer`・`&cdis_prof`・`&cdis_pt_word`・`auto-off`・遅延レイヤー遷移完了・エンドポイント切替・外部ホスト同期（`CMD_SOURCE` / `CMD_SET_PROFILE` / `CMD_BYE` / 切断 / 未到達タイムアウト）の各遷移完了後にエンジンロックおよび同期ロックを解放してから差分を評価し、`changed != 0` の場合のみ 1 回発行する。前回発行と同一状態であれば再発行しない。起動初期化時のベースライン確定ではイベントを発行しない。

## 8. Modifier passthrough

次のいずれかが成立すると、Chordis文字キーおよびシフト／親指キーはかな処理や
シフト処理ではなくdefault layerの同一positionをinvokeする。

- Ctrl、Shift、Alt、GUIのexplicit modifierが有効
- Chordis内蔵holdが有効
- 登録済みimplicit-modifier providerがactive
- module内behaviorがpassthrough状態をacquireしている

press時にdefault bindingをcopyし、releaseでも同じcopyを使う。pressが失敗した
positionのreleaseはconsumeする。

modifier押下中のpressは、modifierとの重なり時間による閾値判定を設けず即座に
passthroughする。したがって、modifier解放直前のロールオーバーで文字キーまたは
親指キーを押した場合もdefault layerへpassthroughされる。

途中のnon-default layerは探索しない。

> **NICOLAとの差分:** modifier passthroughとZMK layer協調はChordis固有である。

## 9. 外部binding境界

Chord Input layerが有効であり、passthrough中でなく、かつ未確定hold-tapが存在しない
状態で、`IDLE`以外の保留入力があるときに、Chordis以外の外部binding（`&trans`で
下位レイヤーへ透過した結果の`&kp ENTER`、`&lt`、`&mt`、`&mo`等を含む）が押された
場合、Chordisの`position_state_changed`リスナーは下流のbehavior実行前に保留中の
Chordis入力を自動的にcommit（flush）する。

これにより、Chord Input layer上に直接または`&trans`経由で配置した外部キーでも、
後発のmodifierやlayer切替が先行かなのromajiへ適用されない。なお、passthrough中
（`TRK_HOLD`や明示的modifier有効中）は自動flushを行わないため、修飾中の外部キー押下
で保持中のmodifierを解除することはない。

Chordis文法外のmodifierまたはlayer behaviorをChord Input layer独自の配置で使い、
passthrough時にdefault layerの同位置bindingへ分岐させたい場合は、従来どおり
`zmk,behavior-chord-input-passthrough`（`ZMK_NC_PASSTHROUGH`）で包む。

passthrough、implicit modifierまたはIME modeをactiveにするbehaviorも外部binding
境界である。active状態またはIMEを変更する前に、保留中のChordis入力をcommit
しなければならない（`&caps_word`・`&shift_word`等の状態を持つ外部providerの起動には
第11章の`ZMK_CDIS_BOUNDARY`を使用する）。

## 10. Passthrough Word

`&cdis_pt_word`はChord Input layerを維持したまま一時的にdefault layerのASCII入力
を使う。

activation:

1. 保留中のChordis入力をcommit
2. 現在の `source_id`（`0` の場合は現在レイヤーに紐づく登録ソース）を記憶
3. IME 英数 keycode を tap（`ime-keycode` 省略時は `source-id = 0` の `keycode`、未登録なら `LANG2`）
4. active状態をacquire

deactivation:

1. active状態をrelease
2. IME 復帰 keycode を tap（`ime-restore-keycode` 省略時は記憶した切替前ソースの `keycode`、未登録なら `LANG1`）
3. 終了原因のkey eventを継続

非継続キーで終了する場合、IME復帰を終了キーより先に送る。したがって終了キー
は復帰後の入力ソースcontextで処理される。

複数instanceは排他的であり、新instanceへの切替時には途中でIME復帰を送らず、
元の記憶 `source_id` を引き継ぐ。

`&cdis_src`、`&cdis_layer`、`&cdis_prof`、`auto-off`、またはエンドポイント切替が発生したときに
`&cdis_pt_word`がactiveであれば、IME復帰keycodeを送らずにactive状態だけを
サイレント解除する（`&cdis_src`ではその後通常どおり切替先ソース自身の`keycode`を送信する）。
また、active中に外部ホスト同期から別ソース／OFF通知が届いても
現在のソースレイヤーは閉じない／切り替えない。

継続対象は英字、数字、modifierおよび`continue-list`とする。`strict-modifiers`が
有効でexplicit modifierが押されている場合、英字・数字のbuilt-in継続を使わず
`continue-list`で判定する。

### 10.1 Passthrough Hold（`&cdis_pt_hold`）

`&cdis_pt_hold`は押下している間だけChordisのpassthrough状態を有効化し、Chord Input
layer上の全文字キー・親指キー・非`boundary-only`のpassthrough wrapperをdefault
layerの同位置bindingへ直接透過させる（ZMKの`&mo 0`は下位レイヤーのため上位の
Chord Input layerを覆せない代替）。

- **press**: 保留中のChordis入力をcommit（`chordis_engine_commit_before_external_binding()`）
  してからpassthrough状態をacquireする。commitに失敗した場合はacquireせずエラーを返す
- **release**: 対応するpressでacquireしていた場合のみpassthrough状態をreleaseする
- **IME・レイヤー非変更**: OSのIME切替keycodeは送信せず、active layerも変更しない。
  押下中に押された透過先キー（マウスドラッグや修飾キー等）はpress時にdefault layer
  bindingが固定されるため、`&cdis_pt_hold`を先に離しても物理releaseまで正常に継続する
- **複数同時押下・他provider共存**: 位置別の押下状態と共有参照カウントにより、複数の
  `&cdis_pt_hold`や`&cdis_pt_word`が重なっても互いの状態を壊さない

## 11. Implicit modifier provider

`passthrough-behaviors`に列挙されたdeviceは、device dataの先頭が`bool active`で
あるprovider ABIへ明示的に参加する。現在サポートするZMK revisionの`&caps_word`
および`&shift_word`はこの条件を満たす。

ZMKまたはproviderのrevision更新時はABIを再検証する。Chordis所有behaviorは、
このprivate data読取ではなく`chordis_passthrough_state_acquire()`と`release()`を
使用できる。

`bool active`の読取はactive化後の検出だけを提供し、pre-activation境界を提供
しない。providerをChord Input layerから有効化する場合は、Chordis-aware activation
adapterまたはprovider自身の明示的C API連携を使い、providerがactiveになる前に
保留入力をcommitする。active化後のpollだけに依存してはならない。

Chord Input layerから`&shift_word`や`&caps_word`など外部providerを起動・トグルする
場合は、`boundary-only`を有効にした`zmk,behavior-chord-input-passthrough`
（`ZMK_CDIS_BOUNDARY`マクロ）で包んで配置する。`boundary-only`を設定したwrapperは、
providerがactiveの間でもdefault-layer bindingへ分岐せず、常に保留入力をcommitして
からinner bindingをinvokeする（ただし遅延OFFの同期完了でChord Input layerが閉じた
直後のpressは通常どおりdefault layerへフォールバックする）。

wrapperを介さずChord Input layerから`&shift_word`や`&caps_word`を直接invokeすると、
起動前に保留されていた入力がproviderのactive化後に出力されることがある。また、
`boundary-only`を指定しない通常のconditional passthrough wrapperは、active時の
再invokeがdefault layerへ分岐するためトグル型providerの代替にはならない。

## 12. Auto-Off

`auto-off-keys`はmodifier maskとencoded keycodeの組を保持する。Chord Input mode
中に一致するshortcutが押されたら、bufferをflushし、active ソースレイヤーを
OFFにし、`current_source_id` を `0` へ戻し、`auto-off-ime-keycode`（明示未指定時は
`source-id = 0` の `keycode`、未登録なら既定`LANG2`、`0`で非送信）を送る。

また、外部ホスト同期によりアクティブホストの `ime_on == true` が判明している場合
（`suppress_layer == true` による通常配列モード中や、ソースレイヤー定義を持たない
単体利用構成を含む）、ソースレイヤーが非アクティブ（default layer 上）であっても
一致する shortcut で遅延 `AUTO_OFF` を武装し、修飾キー解放後にレイヤー変更なしで
`auto-off-ime-keycode`を送信する（`ime_on == false` のときは発火しない）。

これはmulti-step shortcutとIME driftを緩和するが、OS側状態を自動検出するもの
ではない。外部ホスト同期を有効にした場合でも`auto-off-keys`は独立して機能し、
遅延待機中の`AUTO_OFF`は外部ホスト同期ONによってキャンセルされない。また、完了時は
`&cdis_pt_word`をサイレント解除してからflush、active layer があれば layer OFF、
IME英数keycode送信を行う。

## 13. Key repeat

Chordisのかな、文字comboおよびシフトかなはpress/release済みのtap列として出力し、
物理キーをholdしてもrepeatしない。

親指tapも最後のrelease時に1回だけinvokeする。

hold-tapのhold先behaviorおよびdefault-layer passthroughのrepeat特性は、invoke先の
ZMK behaviorに従う。

> **NICOLAとの差分:** NICOLA参考実装は文字および同時打鍵のrepeatを扱う。
> Chordisはかなrepeatを意図的に実装しない。

## 14. 異常系と復旧

### 14.1 tracker上限およびキャプチャキュー上限

文字tracker、物理文字slot、物理親指slotはそれぞれ
`CONFIG_ZMK_CHORDIS_MAX_TRACKERS`件を保持する。既定値は10、設定範囲は2〜32である。
上限到達時は既存状態を回収して、新しい入力を黙って捨てない経路を選ぶ。

未確定hold-tap中の捕捉イベント列（`captured_events`）は
`CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS`件を保持する。既定値は8、設定範囲は
4〜32である。満杯時に新しい捕捉対象イベントが到着した場合は、イベントを黙って捨てず
未確定hold-tapを安全側（`TAP`）へ強制決着させて捕捉済みイベントをすべて再送出し、
新しいイベントを下流へ通過させる。

### 14.2 comboおよびlayout上限

combo tableは`CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS`件を上限とする。既定値は512、設定範囲
は1〜1024であり、DTから生成された不変テーブルとしてFlash（RODATA）上へ1件あたり20 bytes
を配置する（RAMへは複製しない）。また、検索用ビットマップ群（1件あたり3 bits）はファームウェア
ビルド時に実際に有効化されたDTコンボ件数へ厳密適合する静的サイズで確保し、未使用上限分のRAMを
消費しない。`bindings`を指定したbehavior実行型コンボは
`CONFIG_ZMK_CHORDIS_MAX_COMBO_BINDINGS`件（既定値16、設定範囲1〜64）を上限とする。
コンボセット（`zmk,chord-input-combo-set`）は最大32件、配列設定（`zmk,chord-input-layout`）
は最大8件を上限とする。いずれかの上限超過、コンボの`keys`長異常（2〜3以外）、配列設定の
`layers`未指定・空・範囲外・重複はbuildを失敗させ、末尾を黙って切り捨てない。

### 14.3 release欠落

物理親指のrelease欠落は`thumb-watchdog-ms`を復旧境界とする。watchdog後の
遅延releaseは無視する。

### 14.4 flushおよびcancel

mode OFFまたは外部binding境界のflushは、次を行う。

- 未確定hold-tapがあれば`TAP`へ決着し、捕捉済みイベントをロック外で安全に再送出または回収する
- active hold bindingを先にreleaseする
- 保留文字を論理押下順に回収する
- 未使用親指tapを必要に応じて出力する
- timerとtrackerをclearする
- `IDLE`へ戻る

外部ホスト同期等によるcancel（出力なしの破棄）では、未確定hold-tapと捕捉済み
イベントを出力せずに破棄し、timerとtrackerをclearして`IDLE`へ戻る。

### 14.5 排他

通常event、timer callback、flushおよび状態照会は同じengine lockで保護する。
`ZMK_EVENT_RAISE_AT`による捕捉イベントの再送出はリスナーおよびエンジンへ同期的に
再入するため、必ずengine lockを解放してから実行する。

---

## 付記: 仕様差分の一覧

| 項目 | NICOLA | Chordis |
|---|---|---|
| 配列 | 標準配置を規定 | コアは配置非依存、presetで提供 |
| シフト数 | 左右親指の2種類 | 最大4種類 |
| 文字面 | 最大3面 | 最大5面 |
| 通常文字OFF | 単独打鍵を確定 | 判定窓内の後追い親指を受理 |
| 文字コンボ | なし | 2キー、直接3キー、3キーchainをサポート |
| combo candidate | なし | releaseまたは有限のcombo timeoutで確定 |
| 親指先行 | S5保留・1文字使い切り | `oneshot`はNICOLA準拠、`continuous`は即時出力＋連続シフト |
| 親指→文字→親指 | 時刻で再配分（処理B） | `oneshot`は再配分を実装、`continuous`は再配分しない |
| 複数親指 | 適切に振り分け | 物理親指単位の`used`/`consumed`管理（`oneshot`はNICOLA準拠、`continuous`は後押し優先） |
| 親指単独 | 組合せを限定 | 任意tap binding |
| hold-tap | 規定なし | 文字behavior自身の任意hold機能としてtrackerへ統合 |
| 出力 | 配列文字／参考marker | ローマ字HIDまたはraw keycode |
| mode | かな／英数 | ZMK layerとIME keycodeで同期 |
| modifier passthrough | 規定なし | default layerを直接invoke |
| かなrepeat | 参考実装で対応 | 非対応 |
| 緩慢なPrefix | 対応方法を許容 | 親指hold中は対応、設定可能なwatchdogあり |
| 一本指sticky | 対応方法を許容 | 現在は非対応 |
