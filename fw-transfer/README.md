# fw-transfer — v0.5 SEQ 転送と共通生成器（段階1・2）

PC⇔装置の接続経路を、第2世代（v0.5）の共通部品として実装した
もの。生成・通信・実行が初めて一連の仕組みとしてつながった。

## 構成

| ファイル | 役割 | 依存 |
|---|---|---|
| seqwire.h | ワイヤ定義（フレーム・レコード形式・CRC） | なし |
| seq_codec.c/h | フレーム符号化／復号、レコード詰め／戻し、SEQ_BEGIN | engine.h |
| seqgen.c/h | §6 生成器（共通・パラメータ化） | engine.h |
| seq_sender.c/h | 送信側：生成物→フレーム列（sink 抽象） | codec, seqgen |
| table_builder.c/h | 受信側：検証つきイベント表構築 | codec |
| seq_run.c/h | 構築済み表のホスト実行（基準手順） | builder, fw-engine |
| pc_send.c | PC側プログラム（生成→ファイル） | sender |
| rx_run.c | 受信側プログラム（ファイル→構築→実行→EXECLOG） | builder, run |
| test_transfer.c | 統合試験（正常系＋異常系注入） | 全体 |

媒体は sink／ファイルで抽象化してあり、UDP 化は sink の
差し替えで済む。RA8D 側は table_builder と codec をそのまま
使い、LAN 受信部と seq_run のバックエンドだけが実機用になる。

## 実装で確定した事項（仕様への反映が要る点）

- **イベントのワイヤレコードは 48 バイト**。仕様書
  （simulator-architecture §2.1）の「32バイト想定」は、
  同項のフィールド列挙（合計43バイト超）と両立しないため、
  全フィールドを欠落なく運べる最小の整列形として確定した。
- generation はレコードに含めず、領域ごとに SEQ_BEGIN で
  宣言し、受信側が PRESENT へ補う（エンジンの世代照合は
  領域単位で等価）。
- ev_t は seq_id を保持しない。ワイヤ上の seq_id は受信側の
  区画照合専用で、送信側は記述子の区画から付与する。
- START（0x20）は表 CRC32＋データ CRC32 を保持し、受信側が
  確定内容と照合してから実行する（v0.5 の再改訂どおり。
  タスク構成 CRC は TASKCFG 実装時に追加する）。

## ビルドと試験

```
gcc -std=c99 -Wall -Wextra -O1 -o test_transfer \
  test_transfer.c seq_codec.c seqgen.c seq_sender.c \
  table_builder.c seq_run.c ../fw-engine/engine.c \
  ../fw-engine/backend_host.c -lm
./test_transfer            # 22件（正常系・異常系・回帰基準照合）

gcc ... -o pc_send pc_send.c seq_codec.c seqgen.c seq_sender.c ../fw-engine/engine.c -lm
gcc ... -o rx_run  rx_run.c seq_codec.c table_builder.c seq_run.c ../fw-engine/engine.c ../fw-engine/backend_host.c -lm
./pc_send frames.bin                       # 900件・§6 標準
./rx_run  frames.bin --execlog log.bin     # 構築→実行→記録回収
./pc_send f250.bin --targets 250           # 条件変更
./rx_run  frames.bin --rate 0.07           # 読取 100µs/通相当
```

結果は transfer-test-results-2026-11-13.txt。

## 検証の範囲（正直な切り分け）

- ホスト試験済み：上記の生成・転送・構築・実行の一貫動作と、
  異常系7種（破損／表CRC／順序／手順／容量／切断／START照合）
  の拒否と安全停止。
- 未実装（後続段階）：UDP 実転送、RA8D 側 LAN 受信と FSP 統合
  （段階5）、静的検証器（段階4。V-204・V-305〜308 の検証器
  としての実装）、設定ファイル入力（現状は CLI 引数）、
  TASKCFG（0x17）／RUNCFG（0x18）／STATUS（0x35）、
  イベント逐次供給（SEQ の窓送り自体は現行形式のまま
  追加できる：BEGIN の総数宣言と DATA の開始位置指定が
  既にあるため、受信側の窓管理を足す形になる）。
