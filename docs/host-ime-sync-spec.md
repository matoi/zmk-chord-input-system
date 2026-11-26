# ホスト IME 同期（Host IME Sync）設計仕様書

> [!NOTE]
> この文書は、`zmk-chord-input-system`（Chordis）にホスト OS 側の IME 状態を受信してキーボード内の入力ソース（Chord Input layer）を自動切替する拡張機能の **設計仕様書** です（未実装）。
>
> 現行の Chordis 入力方式の規範仕様は [docs/chordis-spec.md](chordis-spec.md) であり、この文書は現行規範仕様を上書きしません。実装着手に合わせて規範仕様・リファレンス・ホストテスト（`tests/host/`）を同時更新します。

---

## 1. 背景・目的・前提条件

### 1.1 背景と目的

現行の Chordis は HID キーイベント送信のみを前提としており、OS やアプリケーション側で IME 状態が切り替わった場合（アプリ切替、パスワード入力欄、`Cmd+Space`、ランチャー、Emacs 等）に、キーボード側の Chord Input layer とホスト IME がずれる（[chordis-spec.md §7.3](chordis-spec.md#L803-L807)）。

本仕様は、[aimdevlee/zmk-gaze-switch](https://github.com/aimdevlee/zmk-gaze-switch) と同等の **ベンダー定義 Raw HID（USB + BLE 両対応）** 通信機構を用いて、ホスト OS の IME 状態をキーボードへ通知し、単一の Chord Input layer を自動同期するための設計を定める。

### 1.2 前提条件と設計方針

- **ターゲット ZMK バージョン**: ZMK **v0.3**（Zephyr 3.5 ベース）
- **対象 OS**: まず **macOS** で実装・検証するが、**Windows / Linux でも同一プロトコル・同一設計で実現可能** であること
- **グレースフル・デグラデーション**: ホスト OS にヘルパーを入れていなくても現行どおり動作し、入れてあれば自動で IME 同期する
- **リポジトリ分離（案 C）**:
  - `zmk-chord-input-system` 単体でファームウェア側（調停コア + オプトイン snippet + Kconfig + ベンダー HID 受信）まで完結させる
  - Rust 製のマルチ OS ホストヘルパー（メニューバー／タスクトレイ常駐アプリ）は別リポジトリ（`chordis-bridge`）へ分離する

### 1.3 アーキテクチャ選定理由（なぜ「キーボード側 Chordis + 軽量 IME 同期」か）

ホスト側で全キー入力をインターセプトして変換する方式（Karabiner-Elements や DriverKit 仮想キーボード）との比較検討の結果、以下の理由から本方式を採用する。

- **打鍵判定品質と ZMK 統合の維持**: [chordis-spec.md](chordis-spec.md) の `d1/d2` 距離比較、`t1/t2` 逐次判定、3 キー chain combo、文字キー内蔵 hold-tap、ZMK レイヤーとの協調を、BLE 接続間隔による時刻量子化や ZMK 側 hold-tap との衝突なしに維持できる。
- **OS への侵入度が最小**: 一般ユーザー権限の常駐アプリ（ドライバ拡張・root デーモン不要）で成立し、macOS の Secure Input や OS アップデートの影響を受けにくい。
- **ポータビリティ**: ヘルパーを導入できない端末（iPad、制限付き PC、ログイン画面等）でも、NICOLA / 薙刀式入力自体はそのまま継続利用できる。
- ※なお、MacBook 内蔵キーボード等の一般キーボード単体で簡易に使う用途は、Karabiner-Elements の JSON（`device_if` で内蔵キーボードのみ有効化）で棲み分ける方が現実的である。

### 1.4 決定事項一覧（D-1 〜 D-10）

| # | 項目 | 決定事項 |
| :-: | --- | --- |
| **D-1** | 通信経路・未導入時互換 | **ベンダー Raw HID（USB + BLE）のみ**（USB シリアル非採用）。ビルド時オプトイン＋実行時はヘルパー未導入ホストでも現行動作を完全維持。USB デバイス名（既定 `HID_1`）は Kconfig で変更可能 |
| **D-2** | キーボード側の切替対象 | `&cdis_config` で指定した **単一の Chord Input layer** の ON/OFF（英数 ↔ かな） |
| **D-3** | `&cdis_on`/`&cdis_off` 調停 | **理由＋`uint8_t` 世代番号による調停**。ローカル即切替（0 ms）＋ `EVT` → `RECONCILE` / `RECONCILE_TIMEOUT` で不一致補正（非対称ルール：`TOGGLE OFF` / `AUTO_OFF` は無反応時の `RECONCILE_TIMEOUT 1` のみ無視し、実イベントありの `RECONCILE 1` には追従）。超低遅延が必要な強制英数ホットキーは `auto-off-keys` と役割分担 |
| **D-4** | `&cdis_pt_word` 協調 | 起動時は通知せずキーボード側で `IME 0` を抑止、終了時のみ `EVT PT_WORD_OFF` → `RECONCILE` でかな復帰を確認 |
| **D-5** | 修飾キー / hold-tap・`auto-off` | 押下中のホスト `IME 0` は全解放まで遅延解除（`LANG2` 非送信、遅延中の `IME 1` でキャンセル）。ホスト `IME 1` は即時適用。`auto-off-keys` は独立維持し完了時に `EVT AUTO_OFF` 送信 |
| **D-6** | 複数ホスト（USB / BLE 切替） | ホスト別スロット記憶＋ `zmk_endpoint_changed` 時に記憶値を 0 ms 仮反映＆切替先へ `EVT ENDPOINT` で即時確認（L5 待ちなし・対称補正）。未導入ホストへ切替時は **OFF リセット** |
| **D-7** | プロトコル・複数キーボード | **8 byte 固定バイナリ**（Usage Page `0xFF9C` / Usage `0x01` / Report ID なし）。ホスト側は全 HID インターフェース単位で独立セッション管理、KB 側はアクティブ出力先にのみ `EVT` 送信 |
| **D-8** | macOS IME 判定ルール | Apple 標準日本語 IM を一次検証対象とし、汎用プロパティ判定（全角英数・`isASCIICapable`・JIS かな除外、`ja` かな系 ON）＋設定による ID 単位オーバーライド＋アプリ切替時の再確認 |
| **D-9** | ホストヘルパー形態・言語 | **Rust によるマルチ OS 共通基盤**、**メニューバー／タスクトレイ常駐アプリ**、ローカルビルド前提（非サンドボックス） |
| **D-10** | リポジトリ構成 | `zmk-chord-input-system` 単体でファーム側まで完結させ、Rust ホストヘルパーは別リポジトリ（`chordis-bridge`）へ分離 |

---

## 2. 全体アーキテクチャ

```mermaid
flowchart LR
    subgraph Host["ホスト OS（chordis-bridge：Rust マルチ OS 常駐アプリ）"]
        IME["OS IME 監視アダプタ<br/>(macOS: TIS + NSWorkspace<br/>将来: Win IMM/TSF, Linux IBus/Fcitx5)"]
        Tray["メニューバー / トレイ UI"]
        Core["共通コア<br/>(8B プロトコル / 複数KBセッション管理<br/>RECONCILE 調停 / ID 設定)"]
        HIDClient["HID クライアント<br/>(macOS: IOKit.hid / 他: hidapi 等)"]
        IME --> Core
        Tray <--> Core
        Core <--> HIDClient
    end

    subgraph Transport["ベンダー定義 Raw HID（Usage Page 0xFF9C / 8 byte）"]
        USB["USB HID (既定 HID_1)"]
        BLE["BLE 第2 GATT HIDS"]
    end

    subgraph FW["zmk-chord-input-system（ZMK v0.3 / central 側のみ）"]
        SyncHID["Host Sync Transport<br/>(USB / BLE 受信 + 送信元識別)"]
        SyncCore["Host Sync Coordinator<br/>(ホスト別記憶・gen 調停・遅延 OFF)"]
        Engine["Chordis Engine<br/>(flush / active_layer / pt_word / auto-off)"]
        Keymap["ZMK Keymap<br/>(layer activate / deactivate)"]
        SyncHID <--> SyncCore
        SyncCore <--> Engine
        SyncCore --> Keymap
    end

    HIDClient <-->|USB 接続| USB
    HIDClient <-->|BLE 接続| BLE
    USB <--> SyncHID
    BLE <--> SyncHID
```

### グレースフル・デグラデーション（ヘルパー有無の挙動差）

- **ビルド時**: Kconfig / snippet（例: `chordis-host-sync-hid`）でオプトイン。無効ビルド時は Flash / RAM / USB ディスクリプタ / BLE GATT 構成への影響ゼロ。
- **実行時（有効ビルド後）**:

| シナリオ | ヘルパー未導入ホスト | ヘルパー導入ホスト |
| --- | --- | --- |
| `&cdis_on` / `&cdis_off` 押下 | 即座にレイヤー切替 + `LANG1`/`LANG2` 送信（現行どおり） | 即座にレイヤー切替（0 ms）+ `LANG1`/`LANG2` + `EVT` → `RECONCILE` で不一致補正 |
| OS / アプリ側で IME が変化 | キーボード側は追従しない（手動再同期） | ヘルパーが `IME OS_CHANGE` を送信 → 自動追従 |
| ホスト切替（USB ↔ BLE 等） | 切替先が未導入なら安全のため OFF リセット（`LANG2` 非送信） | 切替先の記憶値を 0 ms 仮反映＋ `EVT ENDPOINT` で即時実測確認 |
| ヘルパーが終了・クラッシュ | — | `BYE` またはタイムアウト後に手動切替で継続利用可能 |

---

## 3. 詳細仕様

### 3.1 トランスポート仕様（ZMK v0.3 / Zephyr 3.5）

- **採用経路**: ベンダー定義 Raw HID（USB + BLE 両対応）のみ。USB シリアル（CDC ACM）および `zmk-gaze-switch` 相当の `reconnect.c`（非選択 BLE 常時アドバタイズ）は採用しない。
- **ビルド対象とトランスポート独立性**: 分割キーボードでは central 側のみ（`!ZMK_SPLIT || ZMK_SPLIT_ROLE_CENTRAL`）。Kconfig は `depends on ZMK_USB || ZMK_BLE` とし、USB 側・BLE 側をそれぞれ `IS_ENABLED(CONFIG_ZMK_USB)` / `IS_ENABLED(CONFIG_ZMK_BLE)` で独立ガードすることで、**USB 有線専用ボード（RP2040 等）・BLE 専用ボード・USB+BLE 両対応ボード** のいずれでもビルド可能とする。
- **USB HID**:
  - 2 つ目の USB HID デバイスを `usb_hid_register_device()` で登録。
  - デバイス名は Kconfig（例: `CONFIG_ZMK_CHORDIS_HOST_SYNC_USB_DEVICE`、既定 `"HID_1"`）で変更可能とし、`zmk-raw-hid` や `zmk-gaze-switch` と併用時は `HID_2` 等へ退避＋`CONFIG_USB_HID_DEVICE_COUNT` を増やして衝突回避する。
- **BLE GATT HIDS**:
  - ZMK 標準のキーボード用 HIDS とは別に、第 2 の `BT_UUID_HIDS` サービスを `BT_GATT_SERVICE_DEFINE` で定義。
  - 送信元は `conn == NULL`（USB）または `zmk_ble_profile_index(bt_conn_get_dst(conn))`（BLE プロファイル）で識別し、応答は必ず送信元接続へ返す。
  - ※既ペアリング済み端末は、本機能を有効化したファーム書込後に一度 Bluetooth を OFF/ON（または再ペアリング）して GATT キャッシュを更新する必要がある。
- **HID レポートディスクリプタ**:
  - Usage Page: `0xFF9C`（`zmk-raw-hid`=`0xFF60`、`zmk-gaze-switch`=`0xFF9A` と非重複）
  - Usage: `0x01`
  - Report Size: **8 byte**（Input / Output 各 1 本、Report ID なし）
  - USB Full Speed 最小パケット（8 byte）および BLE 最小 ATT MTU（23 byte）に分割なし 1 パケットで収まる。

### 3.2 プロトコル仕様（8 byte 固定バイナリ）

#### Host → Keyboard（Output Report, 8 byte）

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x01` |
| 3 | `type` | `0x01`=`QUERY`（ハンドシェイク・状態照会）、`0x02`=`IME`（IME 状態通知）、`0x03`=`BYE`（ヘルパー終了通知） |
| 4 | `state` | `0x00`=OFF（英数）、`0x01`=ON（かな） ※`IME` 時のみ有効 |
| 5 | `reason` | `IME` 時のみ有効：`0x01`=`CONNECT`、`0x02`=`OS_CHANGE`、`0x03`=`RECONCILE`（OS 変更通知あり／即時一致／`ENDPOINT` 応答）、`0x04`=`RECONCILE_TIMEOUT`（OS 無反応で L5 満了後の再照会） |
| 6 | `gen` | `RECONCILE` / `RECONCILE_TIMEOUT` 時は対応する `EVT` の `gen`（`1..255`）、それ以外は `0` |
| 7 | `reserved` | `0x00`（将来の拡張用予約） |

#### Keyboard → Host（Input Report, 8 byte）

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x01` |
| 3 | `type` | `0x01`=`ACK`（コマンド応答）、`0x02`=`EVT`（キーボード発イベント）、`0xFF`=`ERR`（エラー） |
| 4 | `state` | 現在のキーボード Chord Input 論理状態（`0x00`=OFF, `0x01`=ON） |
| 5 | `reason` / `flags` | `EVT` 時：`0x01`=`TOGGLE`, `0x02`=`AUTO_OFF`, `0x03`=`PT_WORD_OFF`, `0x04`=`ENDPOINT`<br/>`ACK` 時：ビットフラグ（bit0=`me`, bit1=`pt_word`, bit2=`pending_off`）<br/>`ERR` 時：`0x01`=bad header/ver, `0x02`=bad cmd, `0x03`=busy |
| 6 | `gen` | `EVT` 時：発行した `gen`（`1..255`） / `ACK` 時：現在の `awaiting_reconcile_gen`（なし=`0`） |
| 7 | `sender` | `0x00`=USB、`0x10..0x1F`=BLE プロファイル `0..15`、`0xFF`=不明 |

#### 送受信・世代番号（`gen`）ルール

- **応答規約（1 req = 1 resp）**: `QUERY` / `IME` / `BYE` の全コマンドに対してキーボードは 1 件の `ACK`（または `ERR`）を返す（ただしアプリ終了時の `BYE` はホスト側が `ACK` を待たずに閉じてよい）。**`awaiting_reconcile_gen` 待機中や `pt_word` 中に状態適用を無視・破棄した `IME` コマンド（`OS_CHANGE` や旧世代 `RECONCILE` 等）に対しても、必ず正常な `ACK` を返す**（無応答によるホスト側の `ACK` タイムアウト待ちを防ぐ）。
- **ハンドシェイク・`helper_known` 遷移・初回リトライ**:
  - `QUERY` は副作用なしの純粋な状態照会とし、`helper_known` を変更しない。有効な **`IME` コマンド（`CONNECT` / `OS_CHANGE` / `RECONCILE` / `RECONCILE_TIMEOUT`）を受信した時点で `helper_known = true` かつ `ime_on` 有効** とする（`helper_known == true` なら常に `ime_on` がホスト由来の有効値である不変条件を保つ）。
  - ホスト接続時は `QUERY` → `ACK`（`"CS"` + ver `1`）で対象キーボードを検証し、直ちに現在の実測 IME を `IME <actual> CONNECT` で送る。BLE 接続直後は CCCD（Notify 購読）完了前に初回 `QUERY` が失敗し得るため、応答がないデバイスを即座に永久除外せず数秒おいてリトライする。
  - `IME CONNECT` はセッション開始／スリープ復帰／Pause 再開時の権威ある初期同期として、アクティブホストであれば待機中の `awaiting_reconcile_gen` をクリアして適用する（非アクティブホストなら記憶更新のみ）。
- **`ACK` / `EVT` 振り分けと TX 逐次化**: Input Report の `byte[3]`（`type`）でコマンド応答とキーボード発イベントを分離する。キーボード側は `ACK` と `EVT` が同時発生しても欠落・上書きしないよう、同一ワークキューまたは小型 TX キューで逐次送信する。
- **`gen` のラップアラウンド**: `uint8_t`（`1..255`、`0` は「確認待ちなし」の番兵）。インクリメントで `0` になったら `1` へスキップ。比較は大小比較を使わず **完全一致（`==`）のみ** とし、ホスト側は同一接続上の到着順で最新 `EVT` を上書き、再接続時は保留中 `RECONCILE` をクリアする。
- **ホスト側畳み込み（coalescing）と優先度**: `ACK` 待ち中に連続発生した `OS_CHANGE` は最新 1 件に畳み込んで送信する。ただし未送信スロットでは **`RECONCILE` / `RECONCILE_TIMEOUT`（および `CONNECT`）を `OS_CHANGE` より優先し、`OS_CHANGE` が未送信の `RECONCILE` 系を上書きして消してはならない**（直近の OS 変化は送信予定の `RECONCILE` の `state` へ最新実測値として吸収する）。
- **一時停止（Pause）とバージョン不一致**: ホストのメニューバーで一時停止した際は全セッションへ `BYE` を送ってキーボードを手動モード（`helper_known = false`）へ退避させ、再開時に `QUERY` → `CONNECT` からやり直す。`ERR(bad header/ver)` を受けたデバイスはバージョン不一致として UI 通知し、無限リトライしない。

### 3.3 複数キーボード同時接続の仕様

- **ホスト側**: マッチした全 HID インターフェースごとに独立セッション（`QUERY` 認証・送信キュー・畳み込み・`RECONCILE` タイマー・切断検知）を持つ。1 台の遅延や切断が他キーボードへ波及しない。
  - `OS_CHANGE` は認証済みの全セッションへブロードキャストする。
  - `EVT <gen>` への `RECONCILE <gen>` は送信元セッションにのみ返す。
  - 同一キーボードが USB と BLE の両方で同時接続されている場合も、2 つの独立セッションとして安全に共存する（アクティブ側には `EVT`/`RECONCILE`、非アクティブ側には記憶スロット更新のみが走る）。
- **キーボード側**: `EVT` は常に **`helper_known == true` かつ現在アクティブな出力エンドポイント 1 箇所にのみ送信** する（未導入ホストには `EVT` を送らず、USB Interrupt IN バッファの滞留や不要な BLE Notify 失敗を防ぐ）。

### 3.4 Chordis エンジン・既存機能との連携仕様

#### 1. 対象レイヤーと `LANG1` / `LANG2` 非送信原則

- `&cdis_config` に単一の同期対象レイヤー（例: `chord-input-layer = <1>;`）を定義する。`CONFIG_ZMK_CHORDIS_HOST_SYNC=y` 有効時に `chord-input-layer` が未指定、または `<= 0`（default layer）やレイヤー数超過の場合は **ビルドエラー** にする（[chordis-spec.md §3.9](chordis-spec.md#L633) の原則に準拠）。
- ホスト同期由来の ON/OFF では **`ime-keycode`（`LANG1`/`LANG2`）を絶対に送り返さない**。レイヤーと `chordis_active_layer` のみ更新する。
- 状態調停コアは HID/BLE から分離し、`tests/host/run_isolated.sh` で単体テスト可能にする。

#### 2. ローカル切替調停と非対称 `RECONCILE`

- `&cdis_on` / `&cdis_off` 押下時は、まず待機中の `pending_off`（`HOST_SYNC` / `AUTO_OFF` 問わず）をクリアし、即座にレイヤー切替 + `LANG1`/`LANG2` 送信（体感遅延 0 ms）を行う。アクティブホストが `helper_known == true` の場合は `slot[active].ime_on` を新しい論理状態へ更新し、`EVT <gen> <state> TOGGLE` を送信して確認待ち（`awaiting_reconcile_gen = gen`、安全タイムアウト目安 **600〜800 ms**）に入る。待機中の `OS_CHANGE` と `gen` 不一致の `RECONCILE` は破棄する。
- ホストは `TOGGLE` / `AUTO_OFF` / `PT_WORD_OFF` 受信後、**まず即座に現在の TIS 実測値を確認し、すでに `actual_ime == evt.state` であれば L5 を待たず即座に `IME <actual> RECONCILE <gen>` を返す**（`HID_0` が `HID_1` より先に処理完了した場合の不要な待機を省く）。ただし **前の `EVT` から一定時間（目安 200 ms）以内に連続して別の `EVT` が届いた場合（連打中）は、先行する `LANG1`/`LANG2` の反映待ちによる一瞬のフリッカーを防ぐため L5 短縮を行わない**。不一致のとき（または連打中）は OS の IME 変更通知を待ち、通知が届けば即座に `IME <actual> RECONCILE <gen>` を返す。通知が来ないまま能動照会タイマー（L5: 目安 **150〜200 ms**）が満了した場合は TIS を再実測し、**OS 無反応を示す `IME <actual> RECONCILE_TIMEOUT <gen>`** として返す。
- キーボード側の補正ルール（**非対称**）：
  - `TOGGLE ON` / `PT_WORD_OFF` → `RECONCILE 0` または `RECONCILE_TIMEOUT 0`: 強制 OFF へ補正し、`slot[active].ime_on = false` とする（パスワード欄等での OS 拒否対策）。
  - `TOGGLE OFF` / `AUTO_OFF` → **`RECONCILE_TIMEOUT 1`（OS 無反応）**: **ON へ引き戻さず、`slot[active].ime_on = false` も維持する**（他社 IME・他 OS の内部英数サブモードに対する安全マージン）。一方、OS 変更イベントを伴う **`RECONCILE 1`**（例: `auto-off` 直後にかなアプリへ切り替わった場合）は **ON へ追従**し、`slot[active].ime_on = true` へ更新する。
  - `ENDPOINT` → `RECONCILE 0/1`: **双方向（対称）** で切替先の実測値へ合わせ、`slot[active].ime_on` も実測値へ更新する。
- **macOS 標準日本語 IM の未確定中操作（実機確認済み）**:
  - 未確定中に `LANG2` 1 回押しすると変換前状態を維持したまま OS 入力ソースが英字へ切り替わり、`LANG1` 1 回押しでひらがなへ戻るためホスト同期と完全整合する。
  - 未確定中の `LANG2` 2 度押し（英字変換＋英数モード移行）は、default layer の同位置に `&cdis_off` または `&kp LANG2` を配置しておけば 2 回目の `LANG2` がそのまま届いて成立する。

#### 3. `&cdis_pt_word`（Passthrough Word）との協調

- `pt_word` 起動時：ホストへは通知しない。`pt_word` active 中に届くホスト `IME 0`（`OS_CHANGE`）は、スロット記憶の更新は許容しつつ Chord Input layer は閉じず無視する。
- `pt_word` 終了時：`LANG1` 送信と同時に（`helper_known == true` なら）`EVT <gen> 1 PT_WORD_OFF` を送信。確認待ちに入ることで直前の遅延 `OS_CHANGE 0` を破棄しつつ、`RECONCILE` でかな復帰を確認（失敗時は OFF 補正）。
- **`pt_word` active 中の明示 OFF / `auto-off` / エンドポイント切替**：`&cdis_off`・`auto-off` の実行時、および `zmk_endpoint_changed` 検知時に `pt_word` が active であれば、**`LANG1` も `EVT PT_WORD_OFF` も送らずに `pt_word` 状態だけをサイレント解除**（`deactivate_state_only()` 相当）してから OFF／切替先の同期処理へ進む（`LANG2` に反応した `LANG1` 暴発や、切替先への不要な `LANG1` 送信を防ぐ）。

#### 4. 修飾キー / 内蔵 hold-tap 押下中・保留かな・`auto-off-keys` との協調

- **修飾キー / 内蔵 hold-tap 押下中（または release-retry 中）のホスト `IME 0`**:
  - 遅延 OFF 機構は `auto-off-keys` 未設定時でも動作するよう `CHORDIS_AUTO_OFF_ENABLED` の外側へ汎用化し、原因を **`AUTO_OFF`**（完了時に `chordis_engine_flush()` → layer OFF → `LANG2` + `EVT AUTO_OFF`）と **`HOST_SYNC`**（完了時に保留かな・未使用親指 tap を破棄して layer OFF、`LANG2`・`EVT` とも非送信）で明確に分離する。
  - **ホスト主導 OFF 時の保留入力は破棄（cancel）する**：ホストから `IME 0` が届いた時点では OS 側がすでに英数になっているため、`chordis_engine_flush()` でローマ字や親指 tap を吐くと英数欄へ生の英字が誤出力される。したがって `HOST_SYNC` 由来の OFF 確定時（即時・遅延完了時とも）は、修飾キー／内蔵 hold-tap の解放を待ったうえで、残っている未確定の文字 tracker と未使用の親指状態を出力せず破棄（タイマー停止・`IDLE` 復帰）してから `zmk_keymap_layer_deactivate()` を行う（後続の物理 release は安全に無視される）。
  - **遅延 OFF の発火タイミングと 1 ms レース防止**：すべての修飾キーと内蔵 hold-tap が解放され、`chordis_binding_release_pending()` も解消されたタイミング（`chordis_engine_resume_after_binding_release()` からの再評価を含む）で OFF を完了する。さらに、文字キー／親指キーの press 入口で `pending_off` が発火条件を満たしていれば、ワークキュー実行を待たず **同期的に OFF を完了してから default layer へフォールバック** する（修飾キー解放直後の 1 文字目が旧レイヤーで処理されるレースを防ぐ）。
  - 遅延待機中にホスト `IME 1` が届いた場合：**`HOST_SYNC` 由来ならキャンセル、`AUTO_OFF` 由来ならキャンセルしない**（ユーザーの意図的な `auto-off` を優先）。なお `&cdis_on` / `&cdis_off` や `zmk_endpoint_changed` が発生した場合は、原因を問わず待機中の `pending_off` をクリアする。
- **修飾キー / 内蔵 hold-tap 押下中のホスト `IME 1`**: 即座にレイヤーを有効化する（修飾キー押下中は modifier passthrough で文字キーが default layer へ逃げるため安全）。
- **`auto-off-keys`**: 現行どおり独立維持し、Emacs の `C-x` / `M-x` やランチャー起動ホットキーなど **ホスト往復遅延（数十〜百 ms）が 1 打鍵目に間に合わない超低遅延 OFF** を担う。完了時に（`helper_known == true` なら）`slot[active].ime_on = false` へ更新し、`EVT <gen> 0 AUTO_OFF` を送ってホスト同期と整合を取る。

#### 5. 複数ホスト（エンドポイント切替）の状態管理

- スロットごと（`USB`, `BLE_0` .. `BLE_{N-1}`）に `{ helper_known, ime_on }` を記憶する（`helper_known` は有効な `IME` コマンド受信で `true` となり、`QUERY` のみでは変化しない）。
- 非アクティブホストからの `IME` 通知は該当スロットの記憶更新のみ行い、現在のレイヤーは変えない。
- `zmk_endpoint_changed` 検知時：
  1. 切替元の `awaiting_reconcile_gen` および待機中の `pending_off` をクリアし、`pt_word` が active ならサイレント解除する。
  2. 切替先が `helper_known == true` なら、記憶していた `ime_on` を 0 ms で仮反映しつつ、同時に切替先へ `EVT <gen> <state> ENDPOINT` を送信。ホストは `ENDPOINT` 受信時に **L5 待ちを入れず即座に** TIS を実測して `RECONCILE <gen>` を返し、ズレがあれば対称補正する。
  3. 切替先が `helper_known == false`（未導入ホスト）なら、意図せずかな入力にならないよう **OFF リセット**（保留かな・未使用親指 tap は破棄、`LANG2` 非送信、修飾キー押下中は遅延解除）のみ行い、`EVT ENDPOINT` は送らない（ヘルパーが後から起動した場合はホストからの `QUERY` + `CONNECT` で同期される）。
- **切断時のクリア**: `zmk_usb_conn_state_changed` で `ZMK_USB_CONN_HID` 以外（ケーブル抜去・充電専用等）になったとき、BLE 切断時、および `BYE` 受信時は、該当スロットの `helper_known = false` に戻す。

### 3.5 ホスト側ヘルパー設計（`chordis-bridge`・Rust マルチ OS 共通基盤）

```text
chordis-bridge/
├── crates/
│   ├── protocol/     8 byte バイナリエンコード/デコード・共通定数
│   └── core/         複数キーボードセッション管理・RECONCILE 調停・設定管理
└── app/
    ├── transport/    OS 固有 HID アダプタ（インターフェース単位）
    │   ├── macos     IOKit.hid (IOHIDManager + メイン CFRunLoop) ※推奨
    │   └── others    (将来) hidapi 等（Windows / Linux）
    ├── ime/          OS 固有 IME 監視
    │   ├── macos     TIS (HIToolbox) + メイン CFRunLoop + NSWorkspace
    │   ├── windows   (将来) IMM / TSF
    │   └── linux     (将来) IBus / Fcitx5 (D-Bus)
    └── ui/           メニューバー / タスクトレイ UI（tray-icon 等）
```

> [!NOTE]
> macOS の `transport/` について：`hidapi` は標準でホットプラグ着脱イベントを持たず、BLE HID の切断検知や Report ID なしの書き込みで癖が出やすいため、macOS は `IOKit.hid`（`IOHIDManager` を TIS と同じメイン `CFRunLoop` に載せる方式）を直接使う構成を第一候補とする。Windows / Linux では `hidapi` 等へ差し替え可能な trait 境界にする。

#### macOS IME 判定ルール（一次検証対象：Apple 標準日本語 IM）

1. ユーザー設定の明示オーバーライド（Input Source ID 単位の ON/OFF 指定）を最優先。
2. ID に `FullWidthRoman` / `Roman` / `Alphanumeric` / `Direct` を含む場合、および JIS かな入力（`KanaTyping` 等）は OFF (`0`)。
3. `kTISPropertyInputSourceIsASCIICapable == true` は OFF (`0`)。
4. 上記以外で `kTISPropertyInputSourceLanguages` に `"ja"` を含むもの（ひらがな・カタカナ・半角カナ等）は ON (`1`)。
5. それ以外は OFF (`0`)。

- メニューバー UI 等から **現在の Input Source ID を確認できる機能** を提供し、Google 日本語入力・azooKey・かわせみ・ATOK 等のバージョン差・サブモード差も設定ファイルで吸収可能にする。
- OS の TIS を使わない Emacs 内部 IM 等は対象外とする。
- **監視トリガー**: メイン `CFRunLoop` 上の `kTISNotifySelectedKeyboardInputSourceChanged` ＋ `NSWorkspace.didActivateApplicationNotification`（アプリ切替時の再確認）に加え、`NSWorkspace.didWakeNotification`（スリープ復帰）および画面ロック解除通知（`com.apple.screenIsUnlocked`）時にも接続中全セッションへ再同期を行う。
- ローカルビルド前提・非サンドボックスで運用する。

---

## 4. 実装ロードマップ

1. **Phase 1: 規範仕様更新＆調停コア（ホストテスト完備）**
   - [docs/chordis-spec.md](chordis-spec.md) にホスト IME 同期の入力動作規範（通信非依存の層）を追記。
   - `zmk-chord-input-system` に `chordis_host_sync` 調停コア（8 byte パケット処理、`gen` 管理、非対称 `RECONCILE`、`pt_word` 保護・サイレント解除、汎用化された遅延 OFF、複数ホストスロット）を実装し、`tests/host/run_isolated.sh` で網羅的に検証。
2. **Phase 2: ZMK v0.3 ベンダー HID トランスポート＆スニペット**
   - `chordis-host-sync-hid` snippet、`Kconfig`、USB (`HID_1`) / BLE 第 2 HIDS 実装、および `&cdis_config` の `chord-input-layer` プロパティを追加し、実機ファームウェアをビルド検証。
3. **Phase 3: Rust マルチ OS ホストヘルパー（macOS 版初回実装）**
   - `chordis-bridge` リポジトリに `protocol` / `core` / macOS（`IOKit.hid` + TIS + `NSWorkspace` + メニューバー UI）を実装し、USB / BLE・複数キーボード・未確定中 `LANG2` 1回/2回・`pt_word`・ランチャー・Emacs・パスワード欄・スリープ復帰／画面ロック解除で実機 E2E 検証。

---

## 5. 関連する既存ドキュメント・コード

- 規範仕様: [docs/chordis-spec.md](chordis-spec.md)（特に [§7 LayerとIME](chordis-spec.md#L786-L808), [§10 Passthrough Word](chordis-spec.md#L840-L865), [§12 Auto-Off](chordis-spec.md#L894-L902)）
- 設計文書: [docs/design.md](design.md)
- リファレンス: [docs/reference.md](reference.md)
- 関連実装:
  - [behaviors/behavior_cdis_toggle.c](../behaviors/behavior_cdis_toggle.c)
  - [behaviors/behavior_cdis_passthrough_word.c](../behaviors/behavior_cdis_passthrough_word.c)
  - [behaviors/chordis_engine.c](../behaviors/chordis_engine.c)
  - [behaviors/chordis_passthrough_state.c](../behaviors/chordis_passthrough_state.c)
  - [dts/bindings/behaviors/zmk,cdis-config.yaml](../dts/bindings/behaviors/zmk,cdis-config.yaml)
