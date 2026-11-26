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
| **D-3** | `&cdis_on`/`&cdis_off` 調停 | **理由＋`uint8_t` 世代番号による調停**。ローカル即切替（0 ms）＋ `EVT` → `RECONCILE` で不一致補正（非対称ルール：`TOGGLE OFF` は `1` へ引き戻さない）。超低遅延が必要な強制英数ホットキーは `auto-off-keys` と役割分担 |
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
        HIDClient["HID クライアント<br/>(hidapi 等 / インターフェース別セッション)"]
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
- **ビルド対象**: 分割キーボードでは central 側のみ（`!ZMK_SPLIT || ZMK_SPLIT_ROLE_CENTRAL`）。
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
| 5 | `reason` | `IME` 時のみ有効：`0x01`=`CONNECT`、`0x02`=`OS_CHANGE`、`0x03`=`RECONCILE` |
| 6 | `gen` | `RECONCILE` 時は対応する `EVT` の `gen`（`1..255`）、それ以外は `0` |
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

- **ハンドシェイク**: ホスト接続時は `QUERY` → `ACK`（`"CS"` + ver `1`）で対象キーボードを検証し、直ちに現在の実測 IME を `IME <actual> CONNECT` で送る。
- **`ACK` / `EVT` 振り分け**: Input Report の `byte[3]`（`type`）でコマンド応答とキーボード発イベントを分離する。
- **`gen` のラップアラウンド**: `uint8_t`（`1..255`、`0` は「確認待ちなし」の番兵）。インクリメントで `0` になったら `1` へスキップ。比較は大小比較を使わず **完全一致（`==`）のみ** とし、ホスト側は同一接続上の到着順で最新 `EVT` を上書き、再接続時は保留中 `RECONCILE` をクリアする。
- **ホスト側畳み込み（coalescing）**: `ACK` 待ち中に連続発生した `OS_CHANGE` は最新 1 件に畳み込んで送信する。

### 3.3 複数キーボード同時接続の仕様

- **ホスト側**: マッチした全 HID インターフェースごとに独立セッション（`QUERY` 認証・送信キュー・畳み込み・`RECONCILE` タイマー・切断検知）を持つ。1 台の遅延や切断が他キーボードへ波及しない。
  - `OS_CHANGE` は認証済みの全セッションへブロードキャストする。
  - `EVT <gen>` への `RECONCILE <gen>` は送信元セッションにのみ返す。
  - 同一キーボードが USB と BLE の両方で同時接続されている場合も、2 つの独立セッションとして安全に共存する（アクティブ側には `EVT`/`RECONCILE`、非アクティブ側には記憶スロット更新のみが走る）。
- **キーボード側**: `EVT` は常に **現在アクティブな出力エンドポイント 1 箇所にのみ送信** する。

### 3.4 Chordis エンジン・既存機能との連携仕様

#### 1. 対象レイヤーと `LANG1` / `LANG2` 非送信原則

- `&cdis_config` に単一の同期対象レイヤー（例: `chord-input-layer = <1>;`）を定義する。
- ホスト同期由来の ON/OFF では **`ime-keycode`（`LANG1`/`LANG2`）を絶対に送り返さない**。レイヤーと `chordis_active_layer` のみ更新する。
- 状態調停コアは HID/BLE から分離し、`tests/host/run_isolated.sh` で単体テスト可能にする。

#### 2. ローカル切替調停と非対称 `RECONCILE`

- `&cdis_on` / `&cdis_off` 押下時は即座にレイヤー切替 + `LANG1`/`LANG2` 送信（体感遅延 0 ms）＋ `EVT <gen> <state> TOGGLE` をアクティブホストへ送信する。
- `helper_known == true` のときのみ確認待ち（`awaiting_reconcile_gen = gen`、安全タイムアウト目安 **600〜800 ms**）に入り、待機中の `OS_CHANGE` と `gen` 不一致の `RECONCILE` を破棄する。
- ホストは `TOGGLE` / `AUTO_OFF` / `PT_WORD_OFF` 受信後、OS の IME 変更通知が来れば即座に、来なければ能動照会タイマー（L5: 目安 **150〜200 ms**）満了後に TIS を実測して `IME <actual> RECONCILE <gen>` を返す。
- キーボード側の補正ルール（**非対称**）：
  - `TOGGLE ON` / `PT_WORD_OFF` → `RECONCILE 0`: 強制 OFF へ補正（パスワード欄等での OS 拒否対策）。
  - `TOGGLE OFF` / `AUTO_OFF` → `RECONCILE 1`: **ON へ引き戻さない**（他社 IME・他 OS の内部英数サブモードに対する安全マージン）。
  - `ENDPOINT` → `RECONCILE 0/1`: **双方向（対称）** で切替先の実測値へ合わせる。
- **macOS 標準日本語 IM の未確定中操作（実機確認済み）**:
  - 未確定中に `LANG2` 1 回押しすると変換前状態を維持したまま OS 入力ソースが英字へ切り替わり、`LANG1` 1 回押しでひらがなへ戻るためホスト同期と完全整合する。
  - 未確定中の `LANG2` 2 度押し（英字変換＋英数モード移行）は、default layer の同位置に `&cdis_off` または `&kp LANG2` を配置しておけば 2 回目の `LANG2` がそのまま届いて成立する。

#### 3. `&cdis_pt_word`（Passthrough Word）との協調

- `pt_word` 起動時：ホストへは通知しない。`pt_word` active 中に届くホスト `IME 0`（`OS_CHANGE`）は Chord Input layer を閉じず無視する。
- `pt_word` 終了時：`LANG1` 送信と同時に `EVT <gen> 1 PT_WORD_OFF` を送信。確認待ちに入ることで直前の遅延 `OS_CHANGE 0` を破棄しつつ、`RECONCILE` でかな復帰を確認（失敗時は OFF 補正）。

#### 4. 修飾キー / 内蔵 hold-tap 押下中・`auto-off-keys` との協調

- **修飾キー / 内蔵 hold-tap 押下中（または release-retry 中）のホスト `IME 0`**:
  - 既存の `auto-off` と同じく、すべての修飾キーと hold-tap が解放されるまで `chordis_engine_flush()` + `zmk_keymap_layer_deactivate()` を遅延する（ただし `LANG2` は送らない）。
  - 遅延待機中に `IME 1` が届いた場合は遅延 OFF をキャンセルする。
- **修飾キー / 内蔵 hold-tap 押下中のホスト `IME 1`**: 即座にレイヤーを有効化する（修飾キー押下中は modifier passthrough で文字キーが default layer へ逃げるため安全）。
- **`auto-off-keys`**: 現行どおり独立維持し、Emacs の `C-x` / `M-x` やランチャー起動ホットキーなど **ホスト往復遅延（数十〜百 ms）が 1 打鍵目に間に合わない超低遅延 OFF** を担う。完了時に `EVT <gen> 0 AUTO_OFF` を送ってホスト同期と整合を取る。

#### 5. 複数ホスト（エンドポイント切替）の状態管理

- スロットごと（`USB`, `BLE_0` .. `BLE_{N-1}`）に `{ helper_known, ime_on }` を記憶する。
- 非アクティブホストからの `IME` 通知は該当スロットの記憶更新のみ行い、現在のレイヤーは変えない。
- `zmk_endpoint_changed` 検知時：
  1. 切替元の `awaiting_reconcile_gen` をクリア。
  2. 切替先が `helper_known == true` なら、記憶していた `ime_on` を 0 ms で仮反映しつつ、同時に切替先へ `EVT <gen> <state> ENDPOINT` を送信。ホストは `ENDPOINT` 受信時に **L5 待ちを入れず即座に** TIS を実測して `RECONCILE <gen>` を返し、ズレがあれば対称補正する。
  3. 切替先が `helper_known == false`（未導入ホスト）なら、意図せずかな入力にならないよう **OFF リセット**（`LANG2` 非送信、修飾キー押下中は遅延解除）。念のため送った `EVT ENDPOINT` に応答が返れば `helper_known = true` となり実測値へ追従する。
- BLE 切断時・`BYE` 受信時は該当スロットの `helper_known = false` に戻す。

### 3.5 ホスト側ヘルパー設計（`chordis-bridge`・Rust マルチ OS 共通基盤）

```text
chordis-bridge/
├── crates/
│   ├── protocol/     8 byte バイナリエンコード/デコード・共通定数
│   └── core/         複数キーボードセッション管理・RECONCILE 調停・設定管理
└── app/
    ├── transport/    HID アダプタ（hidapi 等、インターフェース単位）
    ├── ime/          OS 固有 IME 監視
    │   ├── macos     TIS (HIToolbox) + メイン CFRunLoop + NSWorkspace
    │   ├── windows   (将来) IMM / TSF
    │   └── linux     (将来) IBus / Fcitx5 (D-Bus)
    └── ui/           メニューバー / タスクトレイ UI（tray-icon 等）
```

#### macOS IME 判定ルール（一次検証対象：Apple 標準日本語 IM）

1. ユーザー設定の明示オーバーライド（Input Source ID 単位の ON/OFF 指定）を最優先。
2. ID に `FullWidthRoman` / `Roman` / `Alphanumeric` / `Direct` を含む場合、および JIS かな入力（`KanaTyping` 等）は OFF (`0`)。
3. `kTISPropertyInputSourceIsASCIICapable == true` は OFF (`0`)。
4. 上記以外で `kTISPropertyInputSourceLanguages` に `"ja"` を含むもの（ひらがな・カタカナ・半角カナ等）は ON (`1`)。
5. それ以外は OFF (`0`)。

- メニューバー UI 等から **現在の Input Source ID を確認できる機能** を提供し、Google 日本語入力・azooKey・かわせみ・ATOK 等のバージョン差・サブモード差も設定ファイルで吸収可能にする。
- OS の TIS を使わない Emacs 内部 IM 等は対象外とする。
- 監視トリガーはメイン `CFRunLoop` 上の `kTISNotifySelectedKeyboardInputSourceChanged` ＋ `NSWorkspace.didActivateApplicationNotification`（アプリ切替時の再確認）。
- ローカルビルド前提・非サンドボックスで運用する。

---

## 4. 実装ロードマップ

1. **Phase 1: 規範仕様更新＆調停コア（ホストテスト完備）**
   - [docs/chordis-spec.md](chordis-spec.md) にホスト IME 同期の規範仕様を追記。
   - `zmk-chord-input-system` に `chordis_host_sync` 調停コア（8 byte パケット処理、`gen` 管理、非対称 `RECONCILE`、`pt_word` 保護、修飾キー押下中遅延 OFF、複数ホストスロット）を実装し、`tests/host/run_isolated.sh` で網羅的に検証。
2. **Phase 2: ZMK v0.3 ベンダー HID トランスポート＆スニペット**
   - `chordis-host-sync-hid` snippet、`Kconfig`、USB (`HID_1`) / BLE 第 2 HIDS 実装、および `&cdis_config` の `chord-input-layer` プロパティを追加し、実機ファームウェアをビルド検証。
3. **Phase 3: Rust マルチ OS ホストヘルパー（macOS 版初回実装）**
   - `chordis-bridge` リポジトリに `protocol` / `core` / macOS (`hidapi` + TIS + `NSWorkspace` + メニューバー UI) を実装し、USB / BLE・複数キーボード・未確定中 `LANG2` 1回/2回・`pt_word`・ランチャー・Emacs・パスワード欄で実機 E2E 検証。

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
