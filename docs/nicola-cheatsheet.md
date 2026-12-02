# NICOLA プリセット チートシート

Chordis の NICOLA プリセット（`dts/behaviors/cdis-nicola.dtsi`）で定義されている全 43 文字キー（D・C・B 段の 32 キー＋NICOLA-J／F 型 E 段の 11 キー）と左右親指キーの一覧です。
元配列は NICOLA 日本語入力コンソーシアムの [NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)（2018年11月正誤表反映）および JIS 規格提案（NICOLA-J／F 型）に基づいています。

- 元規格: [NICOLA 配列規格書](http://nicola.sunicom.co.jp/spec/kikaku.htm)
- 導入手順: [導入ガイド](getting-started.md)
- 設定・カスタマイズ: [リファレンス](reference.md)
- 判定規則・NICOLA 原規格との差分: [Chordis 入力仕様](chordis-spec.md)

## 基本配列（E・D・C・B・A 段）

![NICOLA プリセット配列](images/nicola-layout.svg)

### 操作の要点

- **単独打鍵**: 親指キーを使わずに文字キーを押すと、下段のかな・記号・数字を出力します。
- **左右親指シフト（`thumb-shift-mode = "oneshot"`）**:
  - 左親指（`&cdis_nc_thumb_l`、`shift 0`）との同時打鍵で左上の文字、右親指（`&cdis_nc_thumb_r`、`shift 1`）との同時打鍵で右上の文字を出力します。
  - 原則として、**同じ側の親指**で清音・小書き・長音、**反対側の親指**で濁音・半濁音を入力します。
  - 1 回の親指押下は最大 1 文字で消費されます（連続シフトなし）。親指単独で押して離すと `Space` を出力します。
- **左右領域の厳密準拠**: 小書き専用キーの反対側親指面（空き面）は `KANA_NONE` です（左領域の `D01`「ぁ」・`B01`「ぅ」は左親指のみ、右領域の `C10`「っ」・`B10`「ぉ」は右親指のみ）。
- **E 段（数字・記号）と通常 Shift**: E 段は単独で数字・ハイフン、左右いずれの親指との同時打鍵でも NICOLA-J／F 型の記号を出力します。通常の `Shift` キーを押しながら打鍵すると、Chordis の modifier passthrough により default layer の同位置（`!`、`"`、`#` 等の英数シフト記号）がそのまま出力されます。
- **文字コンボ**: NICOLA プリセット既定では文字コンボは無効です（`&cdis_layout_nicola` に `combo-sets` を追加することで任意に併用できます）。

---

## キー・Behavior 一覧

### E 段（数字・記号段：NICOLA-J／F 型、11 キー）

マクロ展開：`CDIS_NICOLA_LN`（5 キー：`E01`–`E05`）／ `CDIS_NICOLA_RN`（6 キー：`E06`–`E11`）

| ブロック | 規格位置 | Behavior | 単独 | 親指シフト（左・右共通） | 送出 ASCII / 備考 |
| --- | :---: | --- | :---: | :---: | --- |
| 数字左 (`CDIS_NICOLA_LN`) | `E01` | `&cdis_nc_1` | `1` | `？` | `?` (`KEY_QUESTION`) |
| | `E02` | `&cdis_nc_2` | `2` | `／` | `/` (`KEY_SLASH`) ※1 |
| | `E03` | `&cdis_nc_3` | `3` | `〜` | `~` (`KEY_TILDE`) |
| | `E04` | `&cdis_nc_4` | `4` | `「` | `[` (`KEY_LBKT`) |
| | `E05` | `&cdis_nc_5` | `5` | `」` | `]` (`KEY_RBKT`) |
| 数字右 (`CDIS_NICOLA_RN`) | `E06` | `&cdis_nc_6` | `6` | `［` | `[` (`KEY_LBKT`) ※2 |
| | `E07` | `&cdis_nc_7` | `7` | `］` | `]` (`KEY_RBKT`) ※2 |
| | `E08` | `&cdis_nc_8` | `8` | `（` | `(` (`KEY_LPAREN`) |
| | `E09` | `&cdis_nc_9` | `9` | `）` | `)` (`KEY_RPAREN`) |
| | `E10` | `&cdis_nc_0` | `0` | `『` | `{` (`KEY_LBRACE`) ※3 |
| | `E11` | `&cdis_nc_minus` | `-` | `』` | `}` (`KEY_RBRACE`) ※3 |

> - ※1 ローマ字入力の日本語 IME では `/` が既定で「・」（中点）へ変換されることが多く、「／」として確定するかは IME 設定に依存します。
> - ※2 ローマ字入力では `[`・`]` が「「」・「」」へ変換されるため、`E06`/`E07` は `E04`/`E05` と同じ送出になります。
> - ※3 `{`・`}` が「『」・「』」になるか「｛」・「｝」になるかは OS 側 IME に依存します。

### D 段（上段：12 キー）

マクロ展開：`CDIS_NICOLA_LT`（5 キー：`D01`–`D05`）／ `CDIS_NICOLA_RT`（7 キー：`D06`–`D12`）

| ブロック | 規格位置 | Behavior | 単独 | 左親指 (`shift 0`) | 右親指 (`shift 1`) | 備考 |
| --- | :---: | --- | :---: | :---: | :---: | --- |
| 上段左 (`CDIS_NICOLA_LT`) | `D01` | `&cdis_nc_kuten` | `。` | `ぁ` | *(なし)* | 送出 `.`（IME 設定依存） |
| | `D02` | `&cdis_nc_ka` | `か` | `え` | `が` | |
| | `D03` | `&cdis_nc_ta` | `た` | `り` | `だ` | |
| | `D04` | `&cdis_nc_ko` | `こ` | `ゃ` | `ご` | |
| | `D05` | `&cdis_nc_sa` | `さ` | `れ` | `ざ` | |
| 上段右 (`CDIS_NICOLA_RT`) | `D06` | `&cdis_nc_ra` | `ら` | `ぱ` | `よ` | |
| | `D07` | `&cdis_nc_ti` | `ち` | `ぢ` | `に` | |
| | `D08` | `&cdis_nc_ku` | `く` | `ぐ` | `る` | |
| | `D09` | `&cdis_nc_tu` | `つ` | `づ` | `ま` | |
| | `D10` | `&cdis_nc_comma` | `，` | `ぴ` | `ぇ` | 送出 `,`（IME 設定依存） |
| | `D11` | `&cdis_nc_touten` | `、` | *(なし)* | *(なし)* | 送出 `,`（`D10` 単独と同出力） |
| | `D12` | `&cdis_nc_dakuten` | `゛` | `゜` | `゜` | 2018.11 正誤表反映／ローマ字出力では無出力 |

### C 段（中段・ホームポジション：10 キー）

マクロ展開：`CDIS_NICOLA_LM`（5 キー：`C01`–`C05`）／ `CDIS_NICOLA_RM`（5 キー：`C06`–`C10`）

| ブロック | 規格位置 | Behavior | 単独 | 左親指 (`shift 0`) | 右親指 (`shift 1`) | 備考 |
| --- | :---: | --- | :---: | :---: | :---: | --- |
| 中段左 (`CDIS_NICOLA_LM`) | `C01` | `&cdis_nc_u` | `う` | `を` | `ゔ` | |
| | `C02` | `&cdis_nc_si` | `し` | `あ` | `じ` | |
| | `C03` | `&cdis_nc_te` | `て` | `な` | `で` | |
| | `C04` | `&cdis_nc_ke` | `け` | `ゅ` | `げ` | 左手ホーム（QWERTY `F`） |
| | `C05` | `&cdis_nc_se` | `せ` | `も` | `ぜ` | |
| 中段右 (`CDIS_NICOLA_RM`) | `C06` | `&cdis_nc_ha` | `は` | `ば` | `み` | |
| | `C07` | `&cdis_nc_to` | `と` | `ど` | `お` | 右手ホーム（QWERTY `J`） |
| | `C08` | `&cdis_nc_ki` | `き` | `ぎ` | `の` | |
| | `C09` | `&cdis_nc_i` | `い` | `ぽ` | `ょ` | |
| | `C10` | `&cdis_nc_nn` | `ん` | *(なし)* | `っ` | |

### B 段（下段：10 キー）

マクロ展開：`CDIS_NICOLA_LB`（5 キー：`B01`–`B05`）／ `CDIS_NICOLA_RB`（5 キー：`B06`–`B10`）

| ブロック | 規格位置 | Behavior | 単独 | 左親指 (`shift 0`) | 右親指 (`shift 1`) | 備考 |
| --- | :---: | --- | :---: | :---: | :---: | --- |
| 下段左 (`CDIS_NICOLA_LB`) | `B01` | `&cdis_nc_period` | `．` | `ぅ` | *(なし)* | 2018.11 正誤表反映／送出 `.` |
| | `B02` | `&cdis_nc_hi` | `ひ` | `ー` | `び` | |
| | `B03` | `&cdis_nc_su` | `す` | `ろ` | `ず` | |
| | `B04` | `&cdis_nc_hu` | `ふ` | `や` | `ぶ` | |
| | `B05` | `&cdis_nc_he` | `へ` | `ぃ` | `べ` | |
| 下段右 (`CDIS_NICOLA_RB`) | `B06` | `&cdis_nc_me` | `め` | `ぷ` | `ぬ` | |
| | `B07` | `&cdis_nc_so` | `そ` | `ぞ` | `ゆ` | |
| | `B08` | `&cdis_nc_ne` | `ね` | `ぺ` | `む` | |
| | `B09` | `&cdis_nc_ho` | `ほ` | `ぼ` | `わ` | |
| | `B10` | `&cdis_nc_nakaguro` | `・` | *(なし)* | `ぉ` | 2018.11 正誤表反映／送出 `/` |

### A 段（親指：2 キー）

マクロ展開：`CDIS_NICOLA_LH` ／ `CDIS_NICOLA_RH`

| マクロ | 規格位置 | Behavior | 単独 tap | シフト役割 |
| --- | :---: | --- | :---: | --- |
| `CDIS_NICOLA_LH` | `A01` | `&cdis_nc_thumb_l SPACE` | `Space` | 左親指シフト（`shift 0`） |
| `CDIS_NICOLA_RH` | `A02` | `&cdis_nc_thumb_r SPACE` | `Space` | 右親指シフト（`shift 1`） |

---

## 補足・カスタマイズ

- **小型キーボード（片側 5×3 等）での利用**:
  - かな全種（46 清音・21 濁音・5 半濁音・9 小書き・長音・中点・句読点）は `D01`–`D10`・`C01`–`C10`・`B01`–`B10` の 30 キーに収まります（ローマ字出力では `D10` と `D11` がともに `,`、`D12` は無出力）。
  - 5×3 キーボードでは E 段や `D11`/`D12` を省略し、`CDIS_NICOLA_LT`・`CDIS_NICOLA_LM`・`CDIS_NICOLA_RM`・`CDIS_NICOLA_LB`・`CDIS_NICOLA_RB` と `D06`–`D10` の個別 `&cdis_nc_*` を組み合わせて配置してください。
- **NICOLA-A 型など E 段記号の変更**:
  - プリセット include 後に `&cdis_nc_3 { keys = <KEY_3 KANA_NONE KANA_NONE>; };` のように個別ノードの `keys` を上書きできます。
- **小書きキーを左右どちらの親指でも出したい場合**:
  - 例：`&cdis_nc_kuten { keys = <KANA_KUTEN KANA_SMALL_A KANA_SMALL_A>; };` のように空き面を上書きできます。
- **同時打鍵タイミングの調整**:
  - `&cdis_layout_nicola` で `timeout-ms`・`sequential-ratio-threshold`・`sequential-min-overlap-ms` などを配列単位で調整できます。詳細は [リファレンス](reference.md) を参照してください。
