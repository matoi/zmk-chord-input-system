# ホスト IME 同期（Host IME Sync）設計仕様書

> [!NOTE]
> この文書は、`zmk-chord-input-system`（Chordis）とホスト OS 側 `chordis-bridge` 間で入力ソース ID・レイヤー抑止状態・動的プロファイル切替（USB・BLE 両対応）を同期する拡張機能の **設計仕様書** です（プロトコル v4：20 byte 固定バイナリ・接続先別プロファイル動的切替・`&cdis_layer` / `&cdis_prof` 双方向同期・オンデマンド未到達検知対応）。
>
> 入力エンジン上の規範動作は [docs/chordis-spec.md](chordis-spec.md)（§7, §10, §12）に定義されており、この文書は通信プロトコル（20 byte Raw HID）およびホスト側 `chordis-bridge` の仕様を定める。

---

## 1. 背景・目的・設計方針

### 1.1 背景と目的

現行の Chordis は HID キーイベント送信のみを前提としており、OS やアプリケーション側で IME 状態が切り替わった場合（アプリ切替、パスワード入力欄、`Cmd+Space`、ランチャー、Emacs 等）に、キーボード側の Chord Input layer とホスト IME がずれる（[chordis-spec.md §7.3](chordis-spec.md#L803-L807)）。

本仕様は、[aimdevlee/zmk-gaze-switch](https://github.com/aimdevlee/zmk-gaze-switch) と同等の **ベンダー定義 Raw HID（USB + BLE 両対応）** を用いて、ホスト OS の IME 状態をキーボードへ **片方向通知（Host → Keyboard）** し、単一の Chord Input layer をシンプルに自動同期するための設計を定める。

### 1.2 基本原則（シンプル設計：S3 最小双方向モデル）

1. **ホスト側の入力ソース変化に素直に従いつつ、最小の自発通知 `EVT` で双方向同期と未到達検知を行う**:
   - Host → Keyboard は `QUERY` / `SOURCE <id, flags>` / `BYE`（各 1 件に対してキーボードは `ACK` / `ERR` を 1 件返す）。
   - Keyboard → Host は通常応答（`ACK` / `ERR`）に加え、ローカル操作（`&cdis_src` / `&cdis_layer` / エンドポイント切替）を契機とした自発通知 **`EVT`**（`SYNC_REQ` / `LAYER_MODE_CHANGED`）を 1 種類だけ持ち、**キーボード側 `&cdis_layer` ↔ ホスト UI の対等双方向同期** と **オンデマンドの bridge 未到達検知（既定 500 ms）** を省電力（アイドル時通信ゼロ）で実現する。
2. **ローカル操作は現行どおり即切替（0 ms）・ヘルパー未導入／異常終了でも完全動作**:
   - `&cdis_src <source_id>` / `&cdis_layer <mode>` / `auto-off-keys` は接続先ごとの `zmk,chord-input-profile`（または既定 `zmk,chord-input-source`）に基づき動作する。ヘルパー未導入ホストはもちろん、ヘルパーが `BYE` を送れずクラッシュした場合もオンデマンド未到達検知（500 ms）で自動的にキーボード単体動作へ復帰する（グレースフル・デグラデーション）。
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
| **D-2** | キーボード側の切替対象 | 名前付き `zmk,chord-input-source` ノードで定義した `(source_id, layer, keycode)` の統一テーブル（複数入力ソース・複数レイヤー対応） |
| **D-3** | `&cdis_src` と同期モデル | **S2（片方向プロトコル＋ローカル即切替＋ホスト通知に素直に従う）**。超低遅延が必要な強制英数ホットキー（Emacs `C-x`/`M-x` やランチャー起動等）は `auto-off-keys` と役割分担 |
| **D-4** | `&cdis_pt_word` 協調 | `pt_word` active 中はホスト `SOURCE` 通知によるレイヤー切替・解除を抑止する。`&cdis_src` / `auto-off` / ホスト切替時は復帰キーを送らずサイレント解除 |
| **D-5** | 修飾キー / hold-tap・`auto-off` | 押下中のソースレイヤー切替／解除は全解放まで遅延実行（キーコード非送信、保留かな・未使用親指 tap は破棄、同一レイヤーへの `SOURCE` 通知でキャンセル）。現在ソースレイヤーが無い状態からの有効化は即時適用。`auto-off-keys` は独立維持 |
| **D-6** | 複数ホスト（USB / BLE 切替） | ホスト別スロット記憶（`{ helper_known, source_id, suppress_layer }`）を持ち、`zmk_endpoint_changed` 時に記憶値を 0 ms で反映。未導入ホストへ切替時は **`source_id = 0` リセット** |
| **D-7** | プロトコル・複数キーボード | **v2・8 byte 固定バイナリ・片方向（1 req = 1 resp）**（Usage Page `0xFF9C` / Usage `0x01` / Report ID なし）。ホスト側は全 HID インターフェース単位で独立セッション管理 |
| **D-8** | macOS 入力ソース判定ルール | OS で有効な全キーボード入力ソースを言語中立の順序（優先 ASCII → `preferredLanguages` 代表 → 残余 `source_id` 昇順）で 1 対 1 スロット列挙し、`config.toml`（`[[input_sources.slots]]`）で明示オーバーライド可能＋有効入力ソース変更／アプリ切替／スリープ復帰／画面ロック解除時の再同期 |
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
| `&cdis_src <id>` 押下 | 即座にレイヤー切替 + 対象ソースの keycode 送信 | 即座にレイヤー切替（0 ms）+ 対象ソースの keycode 送信（直後にホストの `SOURCE` 通知が来ても冪等に一致） |
| OS / アプリ側で入力ソースが変化 | キーボード側は追従しない（手動再同期） | ヘルパーが `SOURCE <id, flags>` を送信 → 自動追従 |
| ホスト切替（USB ↔ BLE 等） | 切替先が未導入なら安全のため `source_id = 0` リセット（keycode 非送信） | 切替先の記憶値を 0 ms で即反映 |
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
  - ※既ペアリング済み端末（特に macOS）は BLE GATT サービスだけでなく HID Report Map の中身も永続キャッシュするため、本機能を初めて有効化したときや旧 v1〜v3（8 byte）から v4（20 byte）へ更新したときは、Bluetooth OFF/ON だけでは更新されずレポートが 8 byte に切り詰められる場合がある。システム設定 → Bluetooth で「このデバイスの登録を解除」し、キーボード側ボンド消去（`&bt BT_CLR`）のうえ再ペアリングする必要がある。
- **HID レポートディスクリプタ**:
  - Usage Page: `0xFF9C`（`zmk-raw-hid`=`0xFF60`、`zmk-gaze-switch`=`0xFF9A` と非重複）
  - Usage: `0x01`
  - Report Size: **20 byte**（Input / Output 各 1 本、Report ID なし）
  - USB Full Speed 最大パケット（64 byte）および BLE 最小 ATT MTU（23 byte、GATT ペイロード上限 20 byte）に分割なし 1 パケットで収まる。

### 3.2 プロトコル仕様（v4・20 byte 固定バイナリ・最小双方向）

> [!NOTE]
> プロトコル v4（`VERSION = 0x04`、`REPORT_SIZE = 20`）では、v3 の数値入力ソース ID・`SUPPRESS_LAYER`・自発通知 `EVT` を引き継ぎつつ、接続先スロット（USB / BLE 両対応）での動的プロファイル切替（`CMD_SET_PROFILE`）、プロファイル一覧および UTF-8 ラベル照会（`CMD_GET_PROFILE` / `RSP_PROFILE`）、および `ACK` / `EVT` への `profile_id` / `profile_count` / `flags2` 同梱を追加している。旧 v1〜v3 との後方互換は持たず、バージョン不一致時は `ERR(bad header/ver)` で明示的に拒否する。

#### Host → Keyboard（Output Report, 20 byte）

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x04` |
| 3 | `type` | `0x01`=`QUERY`（読み取り専用ハンドシェイク）、`0x02`=`SOURCE`（入力ソース ID および抑止フラグ通知）、`0x03`=`BYE`（終了／一時停止通知）、`0x04`=`SET_PROFILE`（送信元スロットの動的プロファイル切替）、`0x05`=`GET_PROFILE`（プロファイル情報・ラベル照会）、`0x06`=`TRACE_CTL`（打鍵タイミング計測の開始／リース延長／停止、v4 後方互換拡張） |
| 4 | `arg0` | `SOURCE`: `source_id`（`0..=254` または `0xFF`）<br/>`SET_PROFILE`: `profile_id`（`0..=254`、または `0xFF` = DT 既定リセット）<br/>`GET_PROFILE`: プロファイル配列インデックス `index`（`0..profile_count-1`）<br/>`TRACE_CTL`: `ctl_flags`（bit0=`ENABLE`, bit1=`ANONYMIZE`, bit2–7=`0`）<br/>その他は `0` |
| 5 | `arg1` / `flags` | `SOURCE`: bit0=`SUPPRESS_LAYER`、bit1–7=`0`<br/>`GET_PROFILE`: ラベルチャンク番号 `chunk`（`0` = 先頭 12 byte、`1` = 続き 12 byte）<br/>`TRACE_CTL`: `category_mask`（bit0=`COMBO`, bit1=`THUMB`, bit2=`HT`, `0x00`=全カテゴリ有効, bit3–7=`0`）<br/>その他は `0` |
| 6 | `arg2` | `TRACE_CTL`: `lease_sec`（有効期限秒数 `1..=255`、`0`=既定 60 秒、`ENABLE=0` 時は無視）。その他は `0` |
| 7–19 | `reserved` | `0x00`（将来の拡張用予約） |

#### Keyboard → Host（Input Report, 20 byte）

##### `RSP_ACK` (`0x01`) / `RSP_EVT` (`0x02`)

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x04` |
| 3 | `type` | `0x01`=`ACK`（正常応答）、`0x02`=`EVT`（キーボード自発通知） |
| 4 | `source_id` | キーボードが認識しているアクティブな論理 `source_id`（`0..=254` または `0xFF`） |
| 5 | `flags` | bit0=`me`, bit1=`pt_word`, bit2=`pending_off`, bit3=`layer_suppressed`, bit4=`source_registered`, bit5=`no_source_layers`, bit6=`sync_req`（`EVT` 時）, bit7=`layer_mode_changed`（`EVT` 時） |
| 6 | `sender` | `0x00`=USB、`0x10..0x1F`=BLE プロファイル `0..15`、`0xFF`=不明 |
| 7 | `active_layer` | 現在有効な非デフォルトソースレイヤー番号（`0` = default layer、`1..=254` = アクティブなソースレイヤー） |
| 8 | `profile_id` | 送信元スロット（アクティブ時は現在スロット）の有効プロファイル ID（`0..=254`、未定義時は `0xFF`） |
| 9 | `profile_count` | キーボードに定義されているプロファイル総数（`0..=8`） |
| 10 | `flags2` | 拡張フラグ：bit0=`profile_changed`（`EVT` 時：キーボード側 `&cdis_prof` によるプロファイル変更）、bit1=`profile_is_override`（送信元スロットが DT 既定から上書き中）、bit2=`cap_trace`（ファームが `CMD_TRACE_CTL`/`RSP_TRACE` 対応）、bit3=`trace_active`（送信元スロットで計測有効中）、bit4–7=`0`（予約） |
| 11–19 | `reserved` | `0x00`（将来の拡張用予約） |

##### `RSP_PROFILE` (`0x03`, `CMD_GET_PROFILE` への応答)

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x04` |
| 3 | `type` | `0x03`=`RSP_PROFILE` |
| 4 | `index` | 要求されたテーブルインデックス（`0..profile_count-1`） |
| 5 | `profile_id` | 当該プロファイルの `profile-id`（`0..=254`） |
| 6 | `flags` | bit0=`is_default`（フォールバックプロファイル）, bit1=`suppress_layer_default`, bit2=`has_any_layer`, bit3=`is_endpoint_default`（送信元エンドポイントの DT 既定）, bit4=`is_active`（送信元スロットで現在選択中）, bit5=`has_more`（`chunk == 0` かつ `label` が 12 byte 超）, bit6=`chunk` (`0` or `1`), bit7=`0` |
| 7 | `chunk_len` | このパケットに含まれる UTF-8 ラベル断片長（`0..=12`） |
| 8–19 | `label_chunk` | UTF-8 ラベル断片（最大 12 byte、残余は `0x00` パディング） |

##### `RSP_TRACE` (`0x04`, タイミング計測テレメトリ、v4 後方互換拡張)

`CMD_TRACE_CTL(ENABLE=1)` を受信したアクティブエンドポイントスロットに対してのみ、文字コンボ・親指シフト・内蔵 hold-tap の判定ごとに自発送信する。`CONFIG_ZMK_CHORDIS_TIMING_TRACE=y`（`ZMK_CHORDIS_HOST_SYNC` 時の既定）で有効化され、未有効化時はパケットを一切送らない。`CMD_TRACE_CTL` は `helper_known` を変更せず、計測は `ENABLE=0`・`CMD_BYE`・USB/BLE 切断・エンドポイント切替・リース満了（既定 60 秒、ホストが 25 秒間隔で延長）・送信 8 回連続失敗のいずれかで自動停止する。送信は専用 `k_msgq`（満杯時ドロップ）と低優先度ワークキュー（`zmk_workqueue_lowprio_work_q()`）で行い、システムワークキューの入力処理をブロックしない。

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x04` |
| 3 | `type` | `0x04`=`RSP_TRACE` |
| 4 | `seq` | 連番 `0..=255`（エンジン発火ごとに +1、ホスト側で欠損数算出） |
| 5 | `kind` | `0x01`=`COMBO_COMMIT`, `0x02`=`COMBO_ROLLOVER`, `0x03`=`COMBO_GAP_REJECT`, `0x04`=`COMBO_3KEY_CMP`, `0x05`=`COMBO_TIMEOUT`, `0x10`=`THUMB_POSTFIX`, `0x11`=`THUMB_SEQ_CHECK`, `0x12`=`THUMB_3KEY_CMP`, `0x20`=`HT_RESOLVE` |
| 6 | `outcome_flags` | 下位 4 bit = 判定結果コード、上位 4 bit = 補助フラグ（bit7=`ANON` マスク済み） |
| 7 | `layer` | 判定時のアクティブレイヤー番号 |
| 8–9 | `val1_ms` | `uint16 LE` 主時間値（`gap` / `t1` / `d1` / 保持時間、`0xFFFF`=N/A） |
| 10–11 | `val2_ms` | `uint16 LE` 副時間値（`overlap` / `t2` / `d2` / grace 経過、`0xFFFF`=N/A） |
| 12–13 | `limit_ms` | `uint16 LE` 適用設定値（`combo-max-gap-ms` / `timeout-ms` / `tapping-term-ms` 等、`0xFFFF`=N/A） |
| 14–15 | `pos1`, `pos2` | 主キー・相手キーの物理 position（`0xFF`=N/A または匿名化） |
| 16–18 | `kana1`, `kana2`, `result_kana` | かな ID（`0..=208`, `0xF0..=0xF3`=shift 0..3, `0xFD`=binding, `0xFE`=raw keycode, `0xFF`=なし／匿名化） |
| 19 | `aux` | `kind` 依存の補助値（`ratio` 閾値、3 キー目かな ID 等） |

##### `RSP_ERR` (`0xFF`)

| Byte | フィールド | 値 |
| :-: | --- | --- |
| 0–1 | `magic` | `0x43, 0x53`（`"CS"`） |
| 2 | `version` | `0x04` |
| 3 | `type` | `0xFF`=`ERR` |
| 4 | `source_id` | 現在のアクティブ論理 `source_id` |
| 5 | `err` | `0x01`=bad header/ver, `0x02`=bad cmd, `0x03`=busy, `0x04`=bad arg（未登録 `profile_id` / 範囲外 `index`・`chunk`） |
| 6 | `sender` | 送信元エンドポイント |
| 7–19 | `reserved` | `0x00` |

#### 送受信ルール

- **1 req = 1 resp ＋ 自発 `EVT`**: 全コマンドに対してキーボードは 1 件の `ACK` / `RSP_PROFILE` / `ERR` を返す。これに加え、キーボードは `helper_known == true` のアクティブスロットで `&cdis_src`・`&cdis_layer`・`&cdis_prof`・エンドポイント切替が発生したときのみ `EVT` を自発送信する。
- **低遅延ハンドシェイク順序（`SOURCE` 先行＋裏で `GET_PROFILE`）**:
  - 接続時、ホストは `QUERY -> ACK` でバージョン（v4）を確認した直後に、**まず現在の `SOURCE(actual_id, flags)` を即座に送信して入力ソース同期を最速完了**させる（`config.toml` に数値 `profile` が指定されており `ack.profile_id` と異なる場合のみ、必要なら直後に `SET_PROFILE`）。
  - 初回 `SOURCE` の `ACK` 受信後、`ack.profile_count > 0` であればバックグラウンドで `GET_PROFILE(index, chunk)` を順に取得してセッションキャッシュを構築する（12 byte 以下のラベルは 1 往復/件、13〜24 byte は 2 往復/件）。
  - 取得完了時、`config.toml` の `profile`（数値またはラベル文字列）が指定されておりキーボード側のプロファイル一覧に一致する項目が存在し、かつ未適用であれば `CMD_SET_PROFILE` を 1 回送信して自動切替する。
- **オンデマンド未到達検知（既定 500 ms）**:
  - キーボードは `EVT(SYNC_REQ)` 送信と同時に未到達タイマー（`CONFIG_ZMK_CHORDIS_HOST_SYNC_PROBE_TIMEOUT_MS`、既定 500 ms）を開始する。
  - ホストが `EVT` を受信したときの処理：
    - `SessionPhase::Ready`：送信元セッションの `last_ack` を更新。`LAYER_MODE_CHANGED` が `1` なら当該セッションの `suppress_layer = evt.flags.layer_suppressed` を更新（メニューバー UI へ即時反映、`config.toml` は変更しない）し当該セッションへ `SOURCE` を返信。`PROFILE_CHANGED` または `SYNC_REQ` 時も送信元セッションへ無条件で現在の `SOURCE(actual_id, session.suppress_layer)` を返信する。
    - `SessionPhase::Probing`：`in_flight` が無ければ即座に `QUERY` を送信してハンドシェイクを進める。
    - `SessionPhase::Paused` / `VersionMismatch`：無視する。
  - キーボードが期限内に `SOURCE` を受信すればタイマーを解除する。期限内に受信できなければ bridge 未到達と確定し、`helper_known = false` へ自動復帰する（`&cdis_src` 起点なら `suppress_layer` を現在有効プロファイルの既定値へ戻して直前要求ソースのレイヤーを反映、`&cdis_layer` / `&cdis_prof` 起点ならユーザー選択を維持、エンドポイント切替起点なら `profile_override` 解除・`source_id = 0`・既定 `suppress_layer`・default layer へリセット）。
- **ハンドシェイク・`helper_known` 遷移・初回リトライ**:
  - `QUERY` および `GET_PROFILE` は副作用なしの純粋な読み取り照会とし、`helper_known` を変更しない。有効な **`SOURCE` コマンドを受信した時点で `helper_known = true` かつ `{ source_id, suppress_layer }` 有効** とする。
  - BLE 接続直後は CCCD 完了前に初回 `QUERY` が失敗し得るため、応答がないデバイスを数秒おいてリトライする。
- **`suppress_layer`・`profile` のセッション単位管理と畳み込み**:
  - セッションごとに独立した `suppress_layer`（初期値は `config.disable_chord_layer`）とキャッシュ済みプロファイル一覧を保持する。
  - `ACK` 待ち中に連続して `source_id` または `suppress_layer` が変わった場合は最新 1 件に畳み込み、ユーザー操作の `SET_PROFILE` は別スロット（`pending_profile`）で優先送信してから最新 `SOURCE` を送る。
- **一時停止（Pause）・バージョン不一致・レポート長不一致**: メニューバーで一時停止した際は全セッションへ `BYE` を送ってキーボードを手動モード（`helper_known = false`、プロファイル・`suppress_layer` 既定復帰）へ退避させ、再開時に `QUERY` → `SOURCE` → `GET_PROFILE` からやり直す。`ERR(bad header/ver)`（旧 v1〜v3 ファームウェア）または OS 側 BLE HID キャッシュ不整合による v4 レポート切り詰め（8 byte 受信等）を検知したデバイスは `C!` として UI 通知・初回ログ出力を行い、無限リトライしない。

### 3.3 複数キーボード同時接続の仕様

- ホスト側はマッチした全 HID インターフェースごとに独立セッション（`QUERY` 認証・`ACK` 待ち・最新 1 件畳み込み・切断検知）を持つ。1 台の遅延や切断が他キーボードへ波及しない。
- OS の入力ソース変化時（差分送信）に加え、接続時・アプリ切替時・スリープ復帰時・画面ロック解除時は **前回送信値と同じでも無条件に `SOURCE(actual_id, flags)`** を認証済み全セッションへ配信する（冪等なため無害であり、万が一のズレを自動自己修復できる）。
- 同一キーボードが USB と BLE の両方で同時接続されている場合も、2 つの独立セッションとして安全に共存する（アクティブ側にはレイヤー反映、非アクティブ側にはスロット記憶更新のみが走る）。

### 3.4 Chordis エンジン・既存機能との連携仕様

#### 1. 入力ソース定義・通常配列単体利用・状態公開・keycode 非送信原則

- `zmk,chord-input-source` ノードが未定義、または non-default layer（`> 0`）へマップされたノードが 0 件の場合（モジュール導入直後の未設定ビルドや、通常配列のみの単体利用構成を含む）はビルドエラーにせず、**レイヤー自動連動を自動で無効**（`layer_suppressed = true`, `no_source_layers = true`）とし、真の `source_id` / `ime_on` 同期・`auto-off-keys`・ZMK イベント通知のみ機能させる。
- 一方、記述した定義に明確な矛盾がある場合（`source-id == 0xFF`・重複 `source-id`・レイヤー数超過・16 件超過・必須 `keycode` の欠落）は **ビルドエラー** にする（[chordis-spec.md 解説 §3（9）](chordis-spec.md#L682) の原則に準拠）。
- ホスト同期由来のソース切替および `suppress_layer` 切替では **OS 切替キーコード（`LANG1`/`LANG2` 等）を絶対に送り返さない**。
- アクティブホストの統一状態スナップショット（`source_id`, `active_layer`, `endpoint`, `ime_on`, `layer_suppressed`, `helper_known`, `pt_word`, `pending_off`, `source_registered`, `no_source_layers`）は、コア側の `chordis_get_state()`（`<zmk-chordis/state.h>`）および ZMK イベント `zmk_chordis_state_changed`（`<zmk-chordis/events/state_changed.h>`、`state` + `changed` ビットマスク）として公開し、LED・OLED・Prospector 等の他モジュールから購読できるようにする（`chordis_host_sync_get_source_id()` / `chordis_host_sync_is_ime_on()` / `chordis_host_sync_is_layer_suppressed()` / `chordis_host_sync_is_helper_known()` も引き続き利用可能）。
- 同期コアは HID/BLE から分離し、`tests/host/run_isolated.sh` で単体テスト可能にする。

#### 2. ローカル切替（`&cdis_src <source_id>`）とホスト通知の関係

- `&cdis_src <source_id>` 押下時は、待機中の遅延切替（`HOST_SYNC` / `AUTO_OFF` 問わず）をクリアし、即座にレイヤー切替 + 対象ソースの `keycode`（`!= 0` 時）を送信する（体感遅延 0 ms）。ただしアクティブホストが `suppress_layer == true` の間は対象レイヤーを有効化せず（開いているソースレイヤーがあれば閉じて）、論理 `source_id` 更新と `keycode` 送信のみを行う。アクティブホストが `helper_known == true` なら `slot[active].source_id` も新しい値へ更新する。
- アクティブホストから `SOURCE(source_id, flags)` を受信したら、キーボードは特別な抑止ウィンドウを設けず **素直にホストの状態へ追従** する（通常の `&cdis_src` 単発時は直後に同ソースの `SOURCE` 通知が届くため冪等）。
- **macOS 標準日本語 IM の未確定中操作（実機確認済み）**:
  - 未確定中に `LANG2` 1 回押しすると変換前状態を維持したまま OS 入力ソースが英字へ切り替わり、`LANG1` 1 回押しでひらがなへ戻るためホスト同期と完全整合する。
  - 未確定中の `LANG2` 2 度押し（英字変換＋英数モード移行）は、default layer の同位置に `&cdis_src 0` または `&kp LANG2` を配置しておけば 2 回目の `LANG2` がそのまま届いて成立する。
- **S2 設計で意図的に割り切るエッジケース**:
  - パスワード欄の中で誤って `&cdis_src 1` を押した場合、OS の入力ソース変化が起きないため自動 OFF 補正は走らない（フォーカス移動時点で既に `SOURCE 0` により OFF になっており、誤押下時は手動 `&cdis_src 0` または次のアプリ切替で復帰する）。
  - 20 ms 間隔で `&cdis_src 1` → `&cdis_src 0` を超高速連打した場合、途中の `LANG1` に対する `SOURCE 1` で一瞬フリッカーし得るが、最後の `LANG2` に対する `SOURCE 0` で確実に収束する。
  - BLE 接続中に `&cdis_pt_word` を 1〜2 文字で極端に速く（数十 ms 以内に）終了した場合、起動時 `LANG2` 由来の遅延 `SOURCE 0` が `pt_word` 終了後に届き、直後の復帰通知で自己回復するまでの数十 ms だけ一時的に OFF になり得る（実運用で支障が出た場合のみ終了直後の保護窓を追加検討する）。

#### 3. `&cdis_pt_word`（Passthrough Word）との協調

- `pt_word` active 中に届くホスト `SOURCE` 通知は、スロット記憶の更新は許容しつつ現在ソースレイヤーの切替・解除を抑止する（`ACK` は通常どおり返す）。
- **`pt_word` active 中の明示切替 / `auto-off` / エンドポイント切替**: `&cdis_src`・`auto-off` の実行時、および `zmk_endpoint_changed` 検知時に `pt_word` が active であれば、**復帰キーコードを送らずに `pt_word` 状態だけをサイレント解除**（`deactivate_state_only()` 相当）してから切替／OFF の処理へ進む（不要な復帰キーコードの暴発を防ぐ）。

#### 4. 修飾キー / 内蔵 hold-tap 押下中・保留かな・`auto-off-keys` との協調

- **修飾キー / 内蔵 hold-tap 押下中（または release-retry 中）のホスト主導ソースレイヤー切替／解除**:
  - 遅延切替機構は `auto-off-keys` 未設定時でも動作するよう `CHORDIS_AUTO_OFF_ENABLED` の外側へ汎用化し、原因を **`AUTO_OFF`**（完了時に `chordis_engine_flush()` → layer OFF → `auto-off-ime-keycode` / `source 0` keycode）と **`HOST_SYNC`**（完了時に保留かな・未使用親指 tap を破棄して切替先レイヤー `0` または `B` へ遷移、keycode 非送信）で明確に分離する。
  - **ホスト主導の切替／解除時の保留入力は破棄（cancel）する**: ホストから別ソース通知が届いた時点では OS 側がすでに別入力ソースへ移行しているため、`chordis_engine_flush()` でローマ字や親指 tap を吐くと移行先へ誤出力される。したがって `HOST_SYNC` 由来の切替／解除確定時（即時・遅延完了時とも）は、修飾キー／内蔵 hold-tap の解放を待ったうえで、残っている未確定の文字 tracker と未使用の親指状態を出力せず破棄（タイマー停止・`IDLE` 復帰）してからレイヤーを切り替える（後続の物理 release は安全に無視される）。
  - **遅延切替の発火タイミングと 1 ms レース防止**: すべての修飾キーと内蔵 hold-tap が解放され、`chordis_binding_release_pending()` も解消されたタイミング（`chordis_engine_resume_after_binding_release()` からの再評価を含む）で切替を完了する。さらに、文字キー／親指キー／passthrough キーの press 入口で遅延切替が発火条件を満たしていれば、ワークキュー実行を待たず **同期的に切替先レイヤーへ遷移してからそのレイヤーの binding を実行** する（修飾キー解放直後の 1 文字目が旧レイヤーで処理されるレースを防ぐ）。
  - 遅延待機中に現在レイヤーと同じソースへの通知が届いた場合：**`HOST_SYNC` 由来ならキャンセル、`AUTO_OFF` 由来ならキャンセルしない**（ユーザーの意図的な `auto-off` を優先）。また、`HOST_SYNC` の遅延切替実行時点で `pt_word` が active になっていればスキップする。なお `&cdis_src` や `zmk_endpoint_changed` が発生した場合は、原因を問わず待機中の遅延切替をクリアする。
- **ソースレイヤー未有効時のホスト主導レイヤー有効化**: 修飾キー / 内蔵 hold-tap 押下中でも即座にレイヤーを有効化する（修飾キー押下中は modifier passthrough で文字キーが default layer へ逃げるため安全）。
- **`auto-off-keys`**: 現行どおり独立維持し、Emacs の `C-x` / `M-x` やランチャー起動ホットキーなど **ホスト往復遅延（数十〜百 ms）が 1 打鍵目に間に合わない超低遅延 OFF** を担う。完了時に（`helper_known == true` なら）`slot[active].source_id = 0` へ更新する。

#### 5. 複数ホスト（エンドポイント切替）の状態管理

- スロットごと（`USB`, `BLE_0` .. `BLE_{N-1}`）に `{ helper_known, source_id, suppress_layer }` を記憶する（`helper_known` は有効な `SOURCE` コマンド受信で `true` となり、`QUERY` のみでは変化しない）。`sender == 0xFF`（BLE プロファイル未特定）の `SOURCE` / `BYE` はどのスロット・レイヤーも変更せず `ACK`（`me=0, sender=0xFF`）のみ返す。
- 非アクティブホストからの `SOURCE` 通知は該当スロットの記憶更新のみ行い、現在のレイヤーは変えない。
- `zmk_endpoint_changed` 検知時：
  1. 待機中の遅延切替をクリアし、`pt_word` が active ならサイレント解除する。
  2. 切替先が `helper_known == true` なら、記憶していた `{ source_id, suppress_layer }` を 0 ms で反映する（`!suppress_layer` かつ登録レイヤーがあれば対象レイヤーへ切り替え、それ以外は default layer へ戻す。現在レイヤーからの切替・解除は修飾キー押下中なら遅延実行、保留かな・親指 tap は破棄、keycode 非送信）。
  3. 切替先が `helper_known == false`（未導入ホスト）なら、意図せずかな入力にならないよう **OFF リセット**（`source_id = 0`, `suppress_layer = false`、保留かな・未使用親指 tap は破棄、keycode 非送信、修飾キー押下中は遅延解除）する。
- **切断時のクリア**: `zmk_usb_conn_state_changed` で `ZMK_USB_CONN_HID` 以外（ケーブル抜去・充電専用等）になったとき、BLE 切断時、および `BYE` 受信時は、該当スロットの `helper_known` / `source_id` / `suppress_layer` をすべてクリアする。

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

#### macOS 入力ソースマッピングルール（`chordis-bridge` v2）

1. `config.toml` に `[[input_sources.slots]]` が定義されていれば、その明示的な `(id, match_id / match_prefix, label, badge)` 定義を最優先で照合する。未一致の入力ソースは `0xFF`（未マップ）を送信する。
2. `[[input_sources.slots]]` 未指定（自動生成モード）時は、OS で有効かつ選択可能な全キーボード入力ソースを **1 対 1 で欠落なく** 列挙し、言語中立の順序（優先 ASCII-capable 入力ソース → `Locale.preferredLanguages` 各言語の代表入力ソース → 残余を `source_id` 昇順）で `0, 1, 2, ...` を自動採番する（`--list-input-sources` / `--generate-config` / `--write-config` で確認・出力・手動並べ替え可能）。
3. OS の TIS を使わない Emacs 内部 IM 等は対象外とする。
4. **監視トリガー**: メイン `CFRunLoop` 上の `kTISNotifySelectedKeyboardInputSourceChanged`（差分送信）および `kTISNotifyEnabledKeyboardInputSourcesChanged`（自動マップ再構築・再同期）に加え、`NSWorkspace.didActivateApplicationNotification`（アプリ切替）、`NSWorkspace.didWakeNotification`（スリープ復帰）、および画面ロック解除通知（`com.apple.screenIsUnlocked`）時は前回値と同じでも無条件に全セッションへ `SOURCE(actual_id, flags)` を再同期する。
5. ローカルビルド前提・非サンドボックスで運用する。

---

## 4. 実装ロードマップ

1. **Phase 1: 規範仕様更新＆同期コア（ホストテスト完備）**
   - [docs/chordis-spec.md](chordis-spec.md) にホスト入力ソース同期の入力動作規範（通信非依存の層）を追記。
   - `zmk-chord-input-system` に `chordis_host_sync` コア（8 byte パケット処理、`pt_word` 保護・サイレント解除、保留入力破棄付き汎用遅延切替、複数ホストスロット）を実装し、`tests/host/run_isolated.sh` で網羅的に検証。
2. **Phase 2: ZMK v0.3 ベンダー HID トランスポート＆スニペット**
   - `chordis-host-sync-hid` snippet、`Kconfig`、USB (`HID_1`) / BLE 第 2 HIDS 実装、および統一 `zmk,chord-input-source` ノード定義を追加し、実機ファームウェアをビルド検証。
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
  - **方針**: 状態更新・レイヤー切替・`zmk_chordis_state_changed` 発行（`chordis_host_sync_handle_packet()`）は 0 ms 反映・イベント順序・スタック余裕（2048 B）を維持するためシステムワークキューに残し、ブロックし得る **返信送信（`ble_reply` / `usb_reply`）のみ** を別ワークキューへ逃がす（ZMK 本体 `app/src/hog.c` の `hog_work_q` と同じ設計方針）。プロトコルおよびホスト側変更は不要。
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
  - [behaviors/chordis_sources.c](../behaviors/chordis_sources.c)
  - [behaviors/behavior_cdis_source.c](../behaviors/behavior_cdis_source.c)
  - [behaviors/behavior_cdis_passthrough_word.c](../behaviors/behavior_cdis_passthrough_word.c)
  - [behaviors/chordis_engine.c](../behaviors/chordis_engine.c)
  - [behaviors/chordis_passthrough_state.c](../behaviors/chordis_passthrough_state.c)
  - [dts/bindings/behaviors/zmk,cdis-source.yaml](../dts/bindings/behaviors/zmk,cdis-source.yaml)
  - [dts/bindings/behaviors/zmk,behavior-cdis-source.yaml](../dts/bindings/behaviors/zmk,behavior-cdis-source.yaml)
  - [dts/bindings/behaviors/zmk,cdis-config.yaml](../dts/bindings/behaviors/zmk,cdis-config.yaml)
