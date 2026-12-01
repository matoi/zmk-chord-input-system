# Design and Architecture

この文書は chordis の実装構造と、その構造を選んだ理由を説明する。
キー判定、タイミング、出力順序、NICOLA との差分を含む動作仕様は
[Chordis 入力仕様](chordis-spec.md)だけを規範とする。設定方法は
[Reference](reference.md)を参照すること。

## 目的

chordis は、ZMK 上で親指シフト系・同時打鍵系の日本語入力を扱う共通エンジンである。

- NICOLA と薙刀式のプリセットを提供する
- 独自の文字面、親指シフト面、文字コンボを Devicetree で定義できる
- ZMK の通常の layer、modifier、behavior と協調する
- split keyboard と unibody keyboard で同じ判定結果を得る
- ホスト側 IME がローマ字入力モードであることを前提に、HID キー列を出力する

かな漢字変換、任意の Unicode 文字の直接送信は対象外である。標準 HID 経路だけではホスト側 IME 状態を観測できないが、オプトインのホスト IME 同期拡張（[host-ime-sync-spec.md](host-ime-sync-spec.md)）を有効にした場合のみ、外部ホストヘルパー（`chordis-bridge`）から片方向通知を受けて Chord Input layer を同期できる。

## 構成

実装は入力判定を行う engine と、ZMK の各種 behavior を接続する adapter に分かれる。

| ファイル | 責務 |
| --- | --- |
| `behaviors/chordis_engine.c` | tracker、timer、親指シフト、文字コンボ、built-in hold-tap、出力順序、汎用遅延 OFF |
| `behaviors/behavior_cdis.c` | 文字 behavior と engine の接続 |
| `behaviors/behavior_cdis_thumb.c` | 親指 behavior と engine の接続 |
| `behaviors/chordis_char_combo.c` | Devicetree の文字コンボ登録 |
| `behaviors/chordis_sources.c` | 統一入力ソース定義（`zmk,chord-input-source`）の登録と参照 |
| `behaviors/behavior_cdis_source.c` | 入力ソース（layer と OS 切替キー）の切替（`&cdis_src`） |
| `behaviors/behavior_cdis_passthrough.c` | modifier 等を包む passthrough adapter |
| `behaviors/behavior_cdis_passthrough_hold.c` | 押下中のみの default layer passthrough |
| `behaviors/behavior_cdis_passthrough_word.c` | 一時的な ASCII passthrough |
| `behaviors/chordis_passthrough_state.c` | passthrough / passthrough-word の共有状態 |
| `behaviors/behavior_cdis_kana.c` | 確定した kana ID の ZMK behavior 出力 |
| `behaviors/chordis_host_sync.c` | オプトインのホスト IME 同期コア（8 byte プロトコル・ホスト別記憶） |
| `behaviors/chordis_host_sync_hid.c` | ZMK v0.3 向け USB / BLE ベンダー HID トランスポート |

公開ヘッダーは `include/zmk-chordis/`、Devicetree binding は
`dts/bindings/behaviors/`、プリセットは `dts/behaviors/` に置く。

## Behavior adapter と共有 engine

文字キーと親指キーは別々の ZMK behavior だが、判定状態は共有 engine が所有する。
adapter は物理 position、時刻、press/release と各 instance の設定を engine に渡し、
engine がイベントを消費するか、通常の binding を invoke するかを決める。

この分離により、判定規則を ZMK callback ごとに重複実装せず、host test から engine
を直接検証できる。物理キーと論理文字の tracker は分離され、press/release の対応は
position で保持される。

## Hold-Tap イベントキャプチャとリスナー順序

文字キー内蔵 hold-tap（`zmk,behavior-chord-input` の `hold-behavior`）は、ZMK 本体の
`behavior_hold_tap` と同じ `position_state_changed` イベントキャプチャ＋`ZMK_EVENT_RAISE_AT`
リプレイ方式を採用する。

- **リンク順による前段配置**: ZMK v0.3 の `zmk-events.ld` は `.event_subscription`
  セクションをリンク順で配送し、Zephyr モジュールである `chordis_engine.c` は ZMK 本体の
  `behavior_hold_tap.c`・`combo.c`・`keymap.c` より前にリンクされる。これにより、ZMK 本体へ
  パッチを当てずに未確定 hold-tap 中のイベント捕捉と外部キー押下時の自動 flush を実現できる。
- **共存と再入安全性**: 未確定 hold-tap が存在しないときリスナーはイベントを捕捉せず
  `ZMK_EV_EVENT_BUBBLE` を返すため、ZMK 標準の `combos` や default layer の `&hm` / `&lt`
  を妨げない。捕捉イベントの再送出（`ZMK_EVENT_RAISE_AT`）は同期的にリスナー・エンジンへ
  再入するため、必ず捕捉列をローカルへ退避してグローバル配列をクリアし、`chordis_engine_mutex`
  を解放してから送出する。これにより連続 hold-tap（`HT1 → HT2 → K`）でも再入バグなく
  次の未確定 hold-tap へ引き継げる。
- **実効 binding の事前参照**: アクティブレイヤーを上位から走査し、`zmk_behavior_transparent`
  （`&trans`）を透過して実効 binding を解決することで、コンボ／親指競合判定と外部キー自動
  flush の対象判別を副作用なしで行う。

## Devicetree の設計

文字 behavior は `#binding-cells = <0>` とし、かな面や hold 設定を behavior instance
の property に保持する。ZMK の behavior binding cell は最大 2 個なので、最大 5 面の
かな ID と hold 設定を keymap binding の parameter だけでは表せないためである。

親指 behavior は `#binding-cells = <1>` とし、単独 tap 時に呼ぶ基底 behavior の
parameter を keymap から受け取る。入力ソース切替 behavior（`&cdis_src`）も
`source-id` を 1 cell で受け取り、`zmk,chord-input-source` レジストリから対応する
layer と OS 切替 keycode を引く。

プリセットはこの instance 群、layout macro、必要な文字コンボをまとめた DTSI
である。プリセットの include 後に node property を上書きできるため、配列全体を
fork せずに個別キーを調整できる。

## 出力

engine は確定した kana ID を output adapter に渡す。kana ID とローマ字キー列の対応は
`include/zmk-chordis/keys.h` と kana behavior が担い、判定 engine は個々の綴りを
知らない。`CDIS_KEY()` で encode した値は、かな変換を通さず ZMK keycode として扱う。

出力イベントは ZMK の behavior API を通す。未確定入力を commit する境界と、
IME 切替・modifier・passthrough の activation 順序は動作仕様に従う。

## Passthrough の協調

明示的な modifier や layer behavior は passthrough wrapper が担当する。wrapper は
非 passthrough 時には内側の binding を呼び、passthrough 時には同じ position の
default-layer binding を直接 invoke する。release は press 時に選んだ経路へ返し、
途中で状態が変わっても press/release の相手を変えない。

シフト／親指キー（`zmk,behavior-chord-input-thumb`）も文字キーと同じ条件
（`chordis_should_passthrough()`）で default layer へ passthrough する。
これは `Ctrl+Space` / `Cmd+Space` 等のショートカット、`&cdis_pt_word` や
`&caps_word` 中の `Space` 遅延・文字順逆転の解消、および文字キー位置へ配置した
`shift2`/`shift3`（グリッドシフト）のショートカット・英字入力を維持するための
シンプルな統一設計である。検討時に確認したトレードオフとあり得る問題点は次のとおり。

- **modifier 解放直前のロールオーバー**: `Ctrl+C` などの直後、modifier を離し切る前に
  親指キーや文字キーを押すと、通常キーボードと同様に `Mod+Space` 等として
  passthrough される。modifier との重なり時間に閾値を設けてロールオーバーを吸収する
  案も検討したが、全ショートカットにバッファ遅延が乗るうえ、熟練者の素早い
  ショートカット（10〜20 ms 程度の重なり）をかな／親指シフトへ誤判定する副作用が
  大きいため採用しない。
- **default layer の同位置 binding への依存**: passthrough 中は `&cdis_thumb_*` の
  tap parameter ではなく default layer の同位置 binding を invoke する。default layer
  側の親指位置が `&none` 等の特殊な keymap では passthrough 中に反応しなくなる。

状態を内部に持つ外部 behavior は provider ABI、chordis が所有する behavior は
`chordis_passthrough_state_acquire()` / `release()` を使って共有状態へ参加できる。
activation 前に未確定入力を commit する責務は adapter/API 側にある。公開契約と
適用範囲は [Chordis 入力仕様](chordis-spec.md)を参照すること。

## 文字コンボと連続ロールオーバーのトレードオフ

文字コンボのロールオーバー抑止は、2 キー間の交差解放判定・3 キー目到着時の前後ペア
比較・任意の `combo-max-gap-ms` の 3 段階で扱う。

1 打鍵の保持時間が 2 打鍵間隔を超えるような深い連続ロールオーバー（`A` を離し切る
直前に `B`・`C` まで重なる入力）に対しては、3 キー以上をキューに溜めて解放順が出揃う
まで出力を保留する方式も検討余地があるが、通常打鍵の遅延増大と hold-tap／親指シフト
との組み合わせ爆発を避けるため、現行設計では採用していない。このような打鍵傾向で誤爆が
起きる場合は、まず `combo-max-gap-ms`（例: 70〜100 ms から下げて調整）で押下差の
大きい組を入り口で除外する方針をとる。

## Timer と並行性

ZMK callback と delayable work が同じ状態へ触れるため、engine の更新は lock の下で
行う。複数 mutex を跨ぐ場合は `host_sync_mutex` → `chordis_engine_mutex` → `retry_mutex`
の順序を守り、外部 behavior の invoke や HID 出力は再入可能性と lock 順序逆転を
避けるため、状態遷移を確定して `chordis_engine_mutex` を解放してから実行する。

timer は tracker の期限を再評価するための wake-up であり、timer callback の実行時刻
そのものを判定時刻とはみなさない。期限を過ぎた複数候補は engine が決定的な順序で
処理する。

binding の release が一時的に失敗した場合は、共有 retry service が binding と event
を保持する。retry 中に届いた物理 OFF のうち、retry 開始前に physical tracker へ
受理された press に対応するものだけを engine 内の固定長 queue へ時刻付きで保存し、
retry 中に抑止された press の OFF は consume する。timer による出力も停止する。
全 release の成功通知後、OFF event を元の時刻順で適用してから、残った期限を再評価
する。これにより未解放の modifier や layer の影響下へ保留かなを出力せず、tap/hold
判定に必要な物理 release も失わない。

## Split keyboard

chordis は ZMK が中央側へ配送した position event を入力とする。左右どちらで発生した
キーかではなく、ZMK の global position と event timestamp を使用する。そのため、
transport が届ける前の物理時刻を chordis が独自に復元することはない。

split 固有の遅延や欠落は ZMK transport の責務であり、chordis は受信済みイベントに
対して unibody と同じ状態機械を適用する。

## Build integration

`zephyr/module.yml` がこの repository を Zephyr module として公開し、`CMakeLists.txt`
と `Kconfig` が有効になった behavior の source を build へ追加する。Devicetree の
compatible が存在する場合に対応する Kconfig symbol が有効になる。

容量上限は固定長 table の RAM 使用量をビルド時に決めるためのもの:

- `CONFIG_ZMK_CHORDIS_MAX_CHAR_COMBOS`
- `CONFIG_ZMK_CHORDIS_MAX_TRACKERS`
- `CONFIG_ZMK_CHORDIS_HT_MAX_CAPTURED_EVENTS`

値と既定値は [Reference](reference.md)に記載する。

## テスト

`tests/host/` は engine を mock runtime と組み合わせ、イベント列と出力列を比較する。
`tests/host/run_isolated.sh` は一時ディレクトリ内で host test を build・実行する入口で
ある。ZMK integration は実際の keyboard build と組み合わせて確認する。

テストケースの期待値は [Chordis 入力仕様](chordis-spec.md)から導く。実装や過去の
設計文書の記述を期待値の根拠にしない。

## 文書の責務

- [Chordis 入力仕様](chordis-spec.md): 唯一の規範的な動作仕様
- [Reference](reference.md): 公開 behavior、macro、property の使い方
- [Getting Started](getting-started.md): 最小構成の導入手順
- この文書: 実装の分割、依存関係、設計理由

実装変更で動作が変わる場合は、まず仕様を更新し、API が変わる場合だけ Reference
も更新する。設計文書には状態遷移やタイミング規則を複製しない。
