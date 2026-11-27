# ホスト IME 同期（Host IME Sync）設計仕様書

> [!NOTE]
> この文書は、`zmk-chord-input-system`（Chordis）にホスト OS 側の IME 状態を受信してキーボード内の入力ソース（Chord Input layer）および IME 連動機能（`auto-off-keys`・ZMK イベント等）を自動同期する拡張機能の **設計仕様書** です（Phase 1–3 実装済み）。
>
> 入力エンジン上の規範動作は [docs/chordis-spec.md](chordis-spec.md)（§7.3, §10, §12）に定義されており、この文書は通信プロトコル（8 byte Raw HID）およびホスト側 `chordis-bridge` の仕様を定める。

---

## 1. 背景・目的・設計方針

### 1.1 背景と目的

現行の Chordis は HID キーイベント送信のみを前提としており、OS やアプリケーション側で IME 状態が切り替わった場合（アプリ切替、パスワード入力欄、`Cmd+Space`、ランチャー、Emacs 等）に、キーボード側の Chord Input layer とホスト IME がずれる（[chordis-spec.md §7.3](chordis-spec.md#L803-L807)）。

本仕様は、[aimdevlee/zmk-gaze-switch](https://github.com/aimdevlee/zmk-gaze-switch) と同等の **ベンダー定義 Raw HID（USB + BLE 両対応）** を用いて、ホスト OS の IME 状態をキーボードへ **片方向通知（Host → Keyboard）** し、単一の Chord Input layer をシンプルに自動同期するための設計を定める。

### 1.2 基本原則（シンプル設計：S2 モデル）

1. **ホスト側の IME 変化に素直に従う（片方向プロトコル）**:
   - 通信は **Host → Keyboard の片方向通知**（`QUERY` / `IME 0|1` / `BYE`）と **Keyboard → Host の `ACK` / `ERR` 返信のみ** とする（キーボードからの自発イベント `EVT`、世代番号 `gen`、双方向 `RECONCILE` タイマーは持たない）。
2. **ローカル操作は現行どおり即切替（0 ms）・ヘルパー未導入でも完全動作**:
   - `&cdis_on` / `&cdis_off` / `auto-off-keys` はヘルパーの有無にかかわらず即座にレイヤー切替 + `LANG1`/`LANG2` を送る。ヘルパー未導入ホストやヘルパー異常終了時でも、そのまま現行どおり手動操作できる（グレースフル・デグラデーション）。
3. **ターゲット環境とリポジトリ分離**:
   - **ZMK v0.3**（Zephyr 3.5 ベース）、USB 専用・BLE 専用・USB+BLE 両対応のいずれもサポート。
   - **対象 OS**: まず **macOS** 実装だが、**Windows / Linux でも同一プロトコル・同一設計で実現可能** であること。
   - **`zmk-chord-input-system`**: ファームウェア側（同期コア + オプトイン snippet + Kconfig + ベンダー HID 受信）まで単体で完結させる。
   - **`chordis-bridge`（別リポジトリ）**: Rust によるマルチ OS 共通基盤のメニューバー／タスクトレイ常駐アプリ。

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
| **D-3** | `&cdis_on`/`&cdis_off` と同期モデル | **S2（片方向プロトコル＋ローカル即切替＋ホスト通知に素直に従う）**。超低遅延が必要な強制英数ホットキー（Emacs `C-x`/`M-x` やランチャー起動等）は `auto-off-keys` と役割分担 |
| **D-4** | `&cdis_pt_word` 協調 | `pt_word` active 中はホスト `IME 0` でレイヤーを閉じない。`&cdis_off` / `auto-off` / ホスト切替時は `LANG1` を送らずサイレント解除 |
| **D-5** | 修飾キー / hold-tap・`auto-off` | 押下中のホスト `IME 0` は全解放まで遅延解除（`LANG2` 非送信、保留かな・未使用親指 tap は破棄、遅延中の `IME 1` でキャンセル）。ホスト `IME 1` は即時適用。`auto-off-keys` は独立維持 |
| **D-6** | 複数ホスト（USB / BLE 切替） | ホスト別スロット記憶（`{ helper_known, ime_on, suppress_layer }`）を持ち、`zmk_endpoint_changed` 時に記憶値を 0 ms で反映。未導入ホストへ切替時は **OFF リセット** |
| **D-7** | プロトコル・複数キーボード | **8 byte 固定バイナリ・片方向（1 req = 1 resp）**（Usage Page `0xFF9C` / Usage `0x01` / Report ID なし）。ホスト側は全 HID インターフェース単位で独立セッション管理 |
| **D-8** | macOS IME 判定ルール | Apple 標準日本語 IM を一次検証対象とし、汎用プロパティ判定（全角英数・`isASCIICapable`・JIS かな除外、`ja` かな系 ON）＋設定による ID 単位オーバーライド＋アプリ切替／スリープ復帰／画面ロック解除時の再同期 |
| **D-9** | ホストヘルパー形態・言語 | **Rust によるマルチ OS 共通基盤**、**メニューバー／タスクトレイ常駐アプリ**、ローカルビルド前提（非サンドボックス） |
| **D-10** | リポジトリ構成 | `zmk-chord-input-system` 単体でファーム側まで完結させ、Rust ホストヘルパーは別リポジトリ（`chordis-bridge`）へ分離 |

---

## 2. 全体アーキテクチャ

```mermaid
flowchart LR
    subgraph Host["ホスト OS（chordis-bridge：Rust マルチ OS 常駐アプリ）"]
        IME["OS IME 監視アダプタ<br/>(macOS: TIS + NSWorkspace<br/>将来: Win IMM/TSF, Linux IBus/Fcitx5)"]
        Tray["メニューバー / トレイ UI"]
        Core["共通コア<br/>(8B プロトコル / 複数KBセッション管理<br/>最新1件畳み込み / ID 設定)"]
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
        SyncCore["Host Sync Coordinator<br/>(ホスト別記憶・遅延 OFF・保留破棄)"]
        Engine["Chordis Engine<br/>(flush / cancel / active_layer / pt_word)"]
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
| `&cdis_on` / `&cdis_off` 押下 | 即座にレイヤー切替 + `LANG1`/`LANG2` 送信（現行どおり） | 即座にレイヤー切替（0 ms）+ `LANG1`/`LANG2` 送信（直後にホストの `IME` 通知が来ても冪等に一致） |
| OS / アプリ側で IME が変化 | キーボード側は追従しない（手動再同期） | ヘルパーが `IME 0/1` を送信 → 自動追従 |
| ホスト切替（USB ↔ BLE 等） | 切替先が未導入なら安全のため OFF リセット（`LANG2` 非送信） | 切替先の記憶値を 0 ms で即反映 |
| ヘルパーが終了・クラッシュ | — | 何の切替操作も不要でそのまま手動切替を継続可能 |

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

### 3.2 プロトコル仕様（8 byte 固定バイナリ・片方向）

#### Host → Keyboard（Output Report, 8 byte）

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x01` |
| 3 | `type` | `0x01`=`QUERY`（ハンドシェイク・読み取り専用照会）、`0x02`=`IME`（IME 状態およびフラグ通知）、`0x03`=`BYE`（ヘルパー終了／一時停止通知） |
| 4 | `state` | **真のホスト OS IME 状態**（`0x00`=OFF（英数）、`0x01`=ON（かな））※`IME` 時のみ有効、それ以外は `0` |
| 5 | `flags` | `IME` 時のみ有効（それ以外は `0`）：bit0=`SUPPRESS_LAYER`（`0`=レイヤー自動連動、`1`=`ime_on` のみ同期し Chord Input layer を有効化しない）、bit1–7=`0`（予約） |
| 6–7 | `reserved` | `0x00`（将来の拡張用予約） |

#### Keyboard → Host（Input Report, 8 byte）

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x01` |
| 3 | `type` | `0x01`=`ACK`（正常応答）、`0xFF`=`ERR`（エラー） |
| 4 | `state` | 現在のキーボード Chord Input レイヤー状態（`0x00`=OFF, `0x01`=ON） |
| 5 | `flags` / `err` | `ACK` 時：ビットフラグ（bit0=`me`, bit1=`pt_word`, bit2=`pending_off`, bit3=`ime_on`（キーボードが認識しているアクティブ IME 状態）, bit4=`layer_suppressed`（レイヤー抑止またはレイヤーレス構成））<br/>`ERR` 時：`0x01`=bad header/ver, `0x02`=bad cmd, `0x03`=busy |
| 6 | `sender` | `0x00`=USB、`0x10..0x1F`=BLE プロファイル `0..15`、`0xFF`=不明 |
| 7 | `reserved` | `0x00` |

#### 送受信ルール

- **完全 1 req = 1 resp**: `QUERY` / `IME` / `BYE` の全コマンドに対してキーボードは 1 件の `ACK`（または `ERR`）を返す（`pt_word` 中に `IME 0` のレイヤー解除を無視したときも必ず `ACK` を返す。アプリ終了時の `BYE` はホストが `ACK` を待たず閉じてよい）。キーボードからの自発送信は行わない。将来の後方互換拡張のため、送信側は予約ビット・予約バイト（byte 5 bit1–7、byte 6–7、`QUERY`/`BYE` の byte 4–5）に `0` を設定し、受信側は未知の予約ビット・予約バイトを無視する。
- **ハンドシェイク・`helper_known` 遷移・初回リトライ**:
  - `QUERY` は副作用なしの純粋な状態照会とし、`helper_known` を変更しない。有効な **`IME` コマンドを受信した時点で `helper_known = true` かつ `{ ime_on, suppress_layer }` 有効** とする（`helper_known == true` なら常にホスト由来の有効値である不変条件を保つ）。
  - ホスト接続時は `QUERY` → `ACK`（`"CS"` + ver `1`）で対象キーボードを検証し、直ちに現在の実測 IME と `flags` を `IME(actual, flags)` で送る（1 往復で `ime_on` と `suppress_layer` をアトミックに確定）。BLE 接続直後は CCCD（Notify 購読）完了前に初回 `QUERY` が失敗し得るため、応答がないデバイスを即座に永久除外せず数秒おいてリトライする。
- **`suppress_layer` の同期トリガーとフェイルセーフ**:
  - **必須送信**: キーボード接続時（`QUERY` 成功直後および `Resume` 時）・ホスト側設定変更時（チェックボックス切替／`Reload Config`）・復帰再同期時（アプリ切替／スリープ復帰／画面ロック解除／手動 `Sync Now`）に必ず `IME(actual, flags)` を送信する。
  - **フェイルセーフ**: 通常の OS IME 変化時に送る `IME` パケットの byte 5 にも常に現在の `flags` を同梱する（8 byte 固定枠内で追加コストなしに自動自己修復を実現）。
- **ホスト側畳み込み（coalescing）**: `ACK` 待ち中に連続して IME 状態または `suppress_layer` が変わった場合は、最新の `(ime_on, suppress_layer)` 1 件だけに畳み込んで `ACK` 受信後に送信する。
- **一時停止（Pause）とバージョン不一致**: メニューバーで一時停止した際は全セッションへ `BYE` を送ってキーボードを手動モード（`helper_known = false`）へ退避させ、再開時に `QUERY` → `IME` からやり直す。`ERR(bad header/ver)` を受けたデバイスはバージョン不一致として UI 通知し、無限リトライしない。

### 3.3 複数キーボード同時接続の仕様

- ホスト側はマッチした全 HID インターフェースごとに独立セッション（`QUERY` 認証・`ACK` 待ち・最新 1 件畳み込み・切断検知）を持つ。1 台の遅延や切断が他キーボードへ波及しない。
- OS の IME 変化時（差分送信）に加え、接続時・アプリ切替時・スリープ復帰時・画面ロック解除時は **前回送信値と同じでも無条件に `IME <actual>`** を認証済み全セッションへ配信する（冪等なため無害であり、万が一のズレを自動自己修復できる）。
- 同一キーボードが USB と BLE の両方で同時接続されている場合も、2 つの独立セッションとして安全に共存する（アクティブ側にはレイヤー反映、非アクティブ側にはスロット記憶更新のみが走る）。

### 3.4 Chordis エンジン・既存機能との連携仕様

#### 1. 対象レイヤー・通常配列単体利用・状態公開・`LANG1` / `LANG2` 非送信原則

- `CONFIG_ZMK_BEHAVIOR_CHORDIS=y`（Chordis 文字キー使用構成）で `CONFIG_ZMK_CHORDIS_HOST_SYNC=y` を有効にする場合、`&cdis_config` に単一の同期対象レイヤー（例: `chord-input-layer = <1>;`）を定義することが必須であり、未指定または `<= 0`・レイヤー数超過の場合は **ビルドエラー** にする（[chordis-spec.md 解説 §3（9）](chordis-spec.md#L633) の原則に準拠）。
- `CONFIG_ZMK_BEHAVIOR_CHORDIS=n`（通常配列のみ・Chordis 未使用構成）でも `CONFIG_ZMK_CHORDIS_HOST_SYNC=y` を単体で有効化できる。この場合 `chord-input-layer` は省略可能（未指定時はレイヤー切替を行わず、真の `ime_on` 同期・`auto-off-keys`・ZMK イベント通知のみ機能する）。
- ホスト同期由来の ON/OFF および `suppress_layer` 切替では **`ime-keycode`（`LANG1`/`LANG2`）を絶対に送り返さない**。
- アクティブホストの真の IME 状態とレイヤー抑止状態は `chordis_host_sync_is_ime_on()` / `chordis_host_sync_is_layer_suppressed()` および ZMK イベント `zmk_chordis_ime_state_changed`（`<zmk-chordis/events/ime_state_changed.h>`）として公開し、LED・OLED 等の他モジュールから購読できるようにする。
- 同期コアは HID/BLE から分離し、`tests/host/run_isolated.sh` で単体テスト可能にする。

#### 2. ローカル切替（`&cdis_on` / `&cdis_off`）とホスト通知の関係

- `&cdis_on` / `&cdis_off` 押下時は、待機中の `pending_off`（`HOST_SYNC` / `AUTO_OFF` 問わず）をクリアし、即座にレイヤー切替 + `LANG1`/`LANG2` を送信する（体感遅延 0 ms）。ただしアクティブホストが `suppress_layer == true` の間、`&cdis_on` は対象レイヤーを有効化せず論理 `ime_on` 更新と `LANG1` 送信のみを行う。アクティブホストが `helper_known == true` なら `slot[active].ime_on` も新しい論理状態へ更新する。
- アクティブホストから `IME 0` / `IME 1` を受信したら、キーボードは特別な抑止ウィンドウを設けず **素直にホストの状態へ追従** する（通常の `&cdis_on`/`&cdis_off` 単発時は直後に同方向の `IME` が届くため冪等）。
- **macOS 標準日本語 IM の未確定中操作（実機確認済み）**:
  - 未確定中に `LANG2` 1 回押しすると変換前状態を維持したまま OS 入力ソースが英字へ切り替わり、`LANG1` 1 回押しでひらがなへ戻るためホスト同期と完全整合する。
  - 未確定中の `LANG2` 2 度押し（英字変換＋英数モード移行）は、default layer の同位置に `&cdis_off` または `&kp LANG2` を配置しておけば 2 回目の `LANG2` がそのまま届いて成立する。
- **S2 設計で意図的に割り切るエッジケース**:
  - パスワード欄の中で誤って `&cdis_on` を押した場合、OS の IME 変化が起きないため自動 OFF 補正は走らない（フォーカス移動時点で既に `IME 0` により OFF になっており、誤押下時は手動 `&cdis_off` または次のアプリ切替で復帰する）。
  - 20 ms 間隔で `&cdis_on` → `&cdis_off` を超高速連打した場合、途中の `LANG1` に対する `IME 1` で一瞬フリッカーし得るが、最後の `LANG2` に対する `IME 0` で確実に収束する。
  - BLE 接続中に `&cdis_pt_word` を 1〜2 文字で極端に速く（数十 ms 以内に）終了した場合、起動時 `LANG2` 由来の遅延 `IME 0` が `pt_word` 終了後に届き、直後の `IME 1` で自己回復するまでの数十 ms だけ一時的に OFF になり得る（実運用で支障が出た場合のみ終了直後の保護窓を追加検討する）。

#### 3. `&cdis_pt_word`（Passthrough Word）との協調

- `pt_word` active 中に届くホスト `IME 0` は、スロット記憶の更新は許容しつつ Chord Input layer は閉じず無視する（`ACK` は通常どおり返す）。
- **`pt_word` active 中の明示 OFF / `auto-off` / エンドポイント切替**: `&cdis_off`・`auto-off` の実行時、および `zmk_endpoint_changed` 検知時に `pt_word` が active であれば、**`LANG1` を送らずに `pt_word` 状態だけをサイレント解除**（`deactivate_state_only()` 相当）してから OFF／切替先の同期処理へ進む（`LANG2` に反応した `LANG1` 暴発や、切替先への不要な `LANG1` 送信を防ぐ）。

#### 4. 修飾キー / 内蔵 hold-tap 押下中・保留かな・`auto-off-keys` との協調

- **修飾キー / 内蔵 hold-tap 押下中（または release-retry 中）のホスト `IME 0`**:
  - 遅延 OFF 機構は `auto-off-keys` 未設定時でも動作するよう `CHORDIS_AUTO_OFF_ENABLED` の外側へ汎用化し、原因を **`AUTO_OFF`**（完了時に `chordis_engine_flush()` → layer OFF → `LANG2`）と **`HOST_SYNC`**（完了時に保留かな・未使用親指 tap を破棄して layer OFF、`LANG2` 非送信）で明確に分離する。
  - **ホスト主導 OFF 時の保留入力は破棄（cancel）する**: ホストから `IME 0` が届いた時点では OS 側がすでに英数になっているため、`chordis_engine_flush()` でローマ字や親指 tap を吐くと英数欄へ生の英字が誤出力される。したがって `HOST_SYNC` 由来の OFF 確定時（即時・遅延完了時とも）は、修飾キー／内蔵 hold-tap の解放を待ったうえで、残っている未確定の文字 tracker と未使用の親指状態を出力せず破棄（タイマー停止・`IDLE` 復帰）してから `zmk_keymap_layer_deactivate()` を行う（後続の物理 release は安全に無視される）。
  - **遅延 OFF の発火タイミングと 1 ms レース防止**: すべての修飾キーと内蔵 hold-tap が解放され、`chordis_binding_release_pending()` も解消されたタイミング（`chordis_engine_resume_after_binding_release()` からの再評価を含む）で OFF を完了する。さらに、文字キー／親指キーの press 入口で `pending_off` が発火条件を満たしていれば、ワークキュー実行を待たず **同期的に OFF を完了してから default layer へフォールバック** する（修飾キー解放直後の 1 文字目が旧レイヤーで処理されるレースを防ぐ）。
  - 遅延待機中にホスト `IME 1` が届いた場合：**`HOST_SYNC` 由来ならキャンセル、`AUTO_OFF` 由来ならキャンセルしない**（ユーザーの意図的な `auto-off` を優先）。また、`HOST_SYNC` の遅延 OFF 実行時点で `pt_word` が active になっていれば解除をスキップする。なお `&cdis_on` / `&cdis_off` や `zmk_endpoint_changed` が発生した場合は、原因を問わず待機中の `pending_off` をクリアする。
- **修飾キー / 内蔵 hold-tap 押下中のホスト `IME 1`**: 即座にレイヤーを有効化する（修飾キー押下中は modifier passthrough で文字キーが default layer へ逃げるため安全）。
- **`auto-off-keys`**: 現行どおり独立維持し、Emacs の `C-x` / `M-x` やランチャー起動ホットキーなど **ホスト往復遅延（数十〜百 ms）が 1 打鍵目に間に合わない超低遅延 OFF** を担う。完了時に（`helper_known == true` なら）`slot[active].ime_on = false` へ更新する。

#### 5. 複数ホスト（エンドポイント切替）の状態管理

- スロットごと（`USB`, `BLE_0` .. `BLE_{N-1}`）に `{ helper_known, ime_on, suppress_layer }` を記憶する（`helper_known` は有効な `IME` コマンド受信で `true` となり、`QUERY` のみでは変化しない）。`sender == 0xFF`（BLE プロファイル未特定）の `IME` / `BYE` はどのスロット・レイヤーも変更せず `ACK`（`me=0, sender=0xFF`）のみ返す。
- 非アクティブホストからの `IME` 通知は該当スロットの記憶更新のみ行い、現在のレイヤーは変えない。
- `zmk_endpoint_changed` 検知時：
  1. 待機中の `pending_off` をクリアし、`pt_word` が active ならサイレント解除する。
  2. 切替先が `helper_known == true` なら、記憶していた `{ ime_on, suppress_layer }` を 0 ms で反映する（`ime_on && !suppress_layer` なら対象レイヤーを有効化し、それ以外は OFF にする。OFF の場合は修飾キー押下中なら遅延解除、保留かな・親指 tap は破棄、`LANG1`/`LANG2` 非送信）。
  3. 切替先が `helper_known == false`（未導入ホスト）なら、意図せずかな入力にならないよう **OFF リセット**（`ime_on = false`, `suppress_layer = false`、保留かな・未使用親指 tap は破棄、`LANG2` 非送信、修飾キー押下中は遅延解除）する。
- **切断時のクリア**: `zmk_usb_conn_state_changed` で `ZMK_USB_CONN_HID` 以外（ケーブル抜去・充電専用等）になったとき、BLE 切断時、および `BYE` 受信時は、該当スロットの `helper_known` / `ime_on` / `suppress_layer` をすべて `false` に戻す。

### 3.5 ホスト側ヘルパー設計（`chordis-bridge`・Rust マルチ OS 共通基盤）

```text
chordis-bridge/
├── crates/
│   ├── protocol/     8 byte バイナリエンコード/デコード・共通定数
│   └── core/         複数キーボードセッション管理・最新1件畳み込み・設定管理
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
- **監視トリガー**: メイン `CFRunLoop` 上の `kTISNotifySelectedKeyboardInputSourceChanged`（差分送信）に加え、`NSWorkspace.didActivateApplicationNotification`（アプリ切替）、`NSWorkspace.didWakeNotification`（スリープ復帰）、および画面ロック解除通知（`com.apple.screenIsUnlocked`）時は前回値と同じでも無条件に全セッションへ `IME <actual>` を再同期する。
- ローカルビルド前提・非サンドボックスで運用する。

---

## 4. 実装ロードマップ

1. **Phase 1: 規範仕様更新＆同期コア（ホストテスト完備）**
   - [docs/chordis-spec.md](chordis-spec.md) にホスト IME 同期の入力動作規範（通信非依存の層）を追記。
   - `zmk-chord-input-system` に `chordis_host_sync` コア（8 byte パケット処理、`pt_word` 保護・サイレント解除、保留入力破棄付き汎用遅延 OFF、複数ホストスロット）を実装し、`tests/host/run_isolated.sh` で網羅的に検証。
2. **Phase 2: ZMK v0.3 ベンダー HID トランスポート＆スニペット**
   - `chordis-host-sync-hid` snippet、`Kconfig`、USB (`HID_1`) / BLE 第 2 HIDS 実装、および `&cdis_config` の `chord-input-layer` プロパティを追加し、実機ファームウェアをビルド検証。
3. **Phase 3: Rust マルチ OS ホストヘルパー（macOS 版初回実装）**
   - `chordis-bridge` リポジトリに `protocol` / `core` / macOS（`IOKit.hid` + TIS + `NSWorkspace` + メニューバー UI）を実装し、USB / BLE・複数キーボード・未確定中 `LANG2` 1回/2回・`pt_word`・ランチャー・Emacs・パスワード欄・スリープ復帰／画面ロック解除で実機 E2E 検証。

---

## 5. 運用メモ・将来の改善検討

### 5.1 BLE 接続時の IME 切替直後レイテンシ調査（様子見中）

- **観測状況（2026-11-27）**:
  - BLE 接続時（`LiNEA40`・`disable_chord_layer = true`・`LANG1`/`LANG2` 切替）に、IME 切替直後の 1 打目が普段の倍くらい少し引っかかる実感があった。
  - メニューバーの `chordis-bridge` で Sync ON / Pause Sync を切り替えて比較したところ、その場ではどちらも顕著な遅延は再現しなかった。常時発生するボトルネックではなく、タイミング依存の揺らぎと見て現状のまま様子見としている。
- **考えられるタイミング要因**:
  1. **BLE 接続間隔・TX バッファの瞬間的な重なり**: `LANG1`/`LANG2` 直後に `Host→KB Write` と `KB→Host ACK Notify` が走る。`CONFIG_BT_BUF_ACL_TX_COUNT=3` / `CONFIG_BT_L2CAP_TX_BUF_COUNT=5` をキーボード入力・ポインティング（125 Hz トラックボール等）・スプリット通信・Host Sync ACK で共有しているため、1 打目と ACK 送信が同じ接続間隔（7.5〜15 ms）に重なると 1〜2 間隔（+15〜30 ms）ズレ得る。
  2. **返信送信がシステムワークキュー上で実行されている**: [behaviors/chordis_host_sync_hid.c](../behaviors/chordis_host_sync_hid.c) の `answer_requests()` は Zephyr システムワークキュー（優先度 `-1`、協調スレッド）上で直接 `ble_reply()`（`bt_gatt_notify()` → 内部で `bt_att_chan_create_pdu(..., K_FOREVER)`）および `usb_reply()`（`k_sem_take(..., K_MSEC(50))`）を呼んでいる。TX バッファ枯渇時にブロックすると、同じシステムワークキュー上の入力処理（特にスプリット子機からの `peripheral_event_work`）と干渉し得る。
  3. **Host Sync 無関係の要因**: ホスト向け BLE のスレーブレイテンシ（ZMK 既定 `CONFIG_BT_PERIPHERAL_PREF_LATENCY=30`）や、macOS 標準 IME（Kotoeri）自体の切替直後コスト。
  - ※BLE Output Report 特性の `BT_GATT_CHRC_WRITE` は HOGP 仕様上の必須プロパティのため、削除は行わない。
- **再発時の切り分け手順**:
  1. 遅延を感じたタイミングで `chordis-bridge` を **Pause Sync** にし、直ちに解消するか A/B 確認する。
  2. スプリットキーボードの peripheral 側と central 側で体感差があるか確認する。
  3. `chordis-bridge --debug` を一時起動し、`IME changed → tx → rx ACK` の実測ミリ秒を確認する。
- **将来の予防的改善案（返信送信のワークキュー分離）**:
  - **方針**: 状態更新・レイヤー切替・`zmk_chordis_ime_state_changed` 発行（`chordis_host_sync_handle_packet()`）は 0 ms 反映・イベント順序・スタック余裕（2048 B）を維持するためシステムワークキューに残し、ブロックし得る **返信送信（`ble_reply` / `usb_reply`）のみ** を別ワークキューへ逃がす（ZMK 本体 `app/src/hog.c` の `hog_work_q` と同じ設計方針）。プロトコルおよびホスト側変更は不要。
  - **逃がし先の選択肢**:
    - **案 A: `zmk_workqueue_lowprio_work_q()` 流用**（優先度 10, スタック 768 B）— バッテリー報告や RGB が有効な構成では RAM 増がほぼゼロ（返信 `k_msgq` 数十バイトのみ）。バッテリー取得等と重なった瞬間だけ ACK 返信が数十 ms 遅れ得るが、レイヤー切替は先に完了済みで bridge 側 ACK timeout も 1500 ms のため実用影響は極小。低優先度キュー未使用構成では `select ZMK_LOW_PRIORITY_WORK_QUEUE` により約 900 B 増。
    - **案 B: 専用ワークキュー追加**（優先度 5〜6, スタック 768 B）— 他機能の影響を受けない代わり、スレッド＋スタックで約 900〜1024 B の RAM を消費。
  - **共通の副作用・限界**:
    - システムワークキューが詰まる最悪ケースは防げるが、BLE 接続上の TX バッファ競合（`CONFIG_BT_BUF_ACL_TX_COUNT`）自体は変わらないため、+15 ms 程度の軽い揺らぎを完全にゼロにするものではない。
    - 返信 `k_msgq`（例：深さ 4）満杯時は ACK を破棄する扱いとなる（1 in-flight 運用のため通常は最大 1 件）。
    - BLE 返信キュー経由時に `bt_conn_ref` / `bt_conn_unref` の所有権引き継ぎ（送信後・キュー満杯時の解放漏れ防止）を厳密に管理する必要がある。

---

## 6. 関連する既存ドキュメント・コード

- 規範仕様: [docs/chordis-spec.md](chordis-spec.md)（特に [§7 LayerとIME](chordis-spec.md#L786-L822), [§10 Passthrough Word](chordis-spec.md#L854-L884), [§12 Auto-Off](chordis-spec.md#L913-L930)）
- 設計文書: [docs/design.md](design.md)
- リファレンス: [docs/reference.md](reference.md)
- 関連実装:
  - [behaviors/chordis_host_sync.c](../behaviors/chordis_host_sync.c)
  - [behaviors/chordis_host_sync_hid.c](../behaviors/chordis_host_sync_hid.c)
  - [behaviors/behavior_cdis_toggle.c](../behaviors/behavior_cdis_toggle.c)
  - [behaviors/behavior_cdis_passthrough_word.c](../behaviors/behavior_cdis_passthrough_word.c)
  - [behaviors/chordis_engine.c](../behaviors/chordis_engine.c)
  - [behaviors/chordis_passthrough_state.c](../behaviors/chordis_passthrough_state.c)
  - [dts/bindings/behaviors/zmk,cdis-config.yaml](../dts/bindings/behaviors/zmk,cdis-config.yaml)
