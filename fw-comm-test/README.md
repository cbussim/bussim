# 通信テストプログラム（基板側・RA8P）

## 目的

仕様フルセットのバスシミュレーター（`fw-ra8d-sender/` ／
`fw-ra8p-receiver/`）に先立つ、**最初の疎通確認用プログラム**。
MPU役の基板（AP-RA8P-0A）で動き、「IRQ割込みでバスから取り込む →
キュー → UDPでPCへ送る」と「PCからのUDP受信 → キュー → IRQの
タイミングでバスへ書き出す」の往復が通ることだけを確認する。

parameters.md の仕様（送信モード選択、ヘルスチェック、パラメータ
一括／個別設定、連番検証など）は**入れていない**。疎通が取れたら
本命の実装に進むための足場である。

ただし**パケット定義の設定可能性だけは追加した**。このプログラムが
シミュレータの骨格になるためで、定義は固定せず、PCからUDPで渡して
切り替えられる（「パケット定義の設定」の節参照）。

## 処理の流れ

```
バス（FPGA役）                RA8P（本プログラム）                    PC（サーバ）
     │  IRQ0（セクタ割込み）        │                                    │
     │ ────────────────────────▶   │                                    │
     │  7ワード読出（固定アドレス）  │                                    │
     │                              ├─ 加工（マジック＋通しカウンタ付加）  │
     │                              ├─ キュー投入（xQueueSendFromISR）    │
     │                              │   UDP送信タスクが読出               │
     │                              ├─ UDP送信（20バイト）────────────▶ 受信・表示
     │                              │                                    │
     │                              │   UDP受信タスクが受信・検証         │
     │                              │ ◀──────────── UDP送信（20バイト）─┤
     │                              ├─ キュー投入                         │
     │  7ワード書出（次のIRQ0で）     │                                    │
     │ ◀────────────────────────   │                                    │
     （繰り返し）
```

- 取込は IRQ0 コールバック内で完結（7ワード読出→整形→キュー投入）。
- 書出も IRQ0 コールバック内：書出待ちキューに1件あれば取り出して
  7ワード書き出す（書出タイミング＝IRQ0のタイミング）。
  **書出待ちが無いときは、現在のパケット定義でテストメッセージを
  1件生成して書き出す**（次節）。
- 統計 `comm_stats_t`（割込み数、バス受信数、UDP送受信数、バス書出数、
  キュー溢れ数×2、UDPエラー数×2、パケット定義の受理／却下／切替／
  生成数）を保持。デバッガから `comm_test_stats()` の戻り先を
  ウォッチして確認する。

## パケット定義の設定（PC → UDP → 基板）

パケット定義（`pkt_def_t`）は固定せず、PCから**UDPポート50022**へ
固定長データグラムで渡す。データ側のポート（50021）とは分けてある。

| オフセット（バイト） | 内容（いずれも u16、little-endian） |
|---|---|
| 0 | マジック = 0xDF10 |
| 2 | バージョン = 1 |
| 4 | msg_words（1メッセージのワード数。既定7） |
| 6 | kind_format（0=案Aニブル／1=案Bバイト） |
| 8 | kind_reply（既定 0xC） |
| 10 | kind_sweep（既定 0x8） |
| 12 | sweep_interval（リプライ何通ごとにスイープ1通。既定8、0=なし） |
| 14 | hdr_words（ヘッダ部のワード数。既定0） |
| 16 | payload_pattern（0=増分／1=固定 0xA55A／2=カウンタ） |
| 18–23 | reserved（0） |

渡し方と切替の意味：

- **定期的に渡しても、繰り返し再生の最初だけ渡してもよい。** 基板は
  最後に受理した定義を保持し続けるため、どちらでも結果は同じになる。
- **途中で新しい定義が来たら、その時点から切り替わる。** 正確には、
  受理した定義は pending に置かれ、**次のメッセージ生成開始時
  （メッセージ境界）で active になる**。生成中の1メッセージの途中で
  定義が混ざることはない。
- 受理の条件は magic／version／値域の検証通過。弾いた件数は統計の
  `pkt_def_rejected` に残る。pending が未適用の間に次の定義が来たら
  **最新のものが勝つ**。
- **定義が一度も来ていなければ既定値で動く**（7ワード、案A、
  リプライ0xC／スイープ0x8、8通ごと、ヘッダ0、増分パターン）。
  既定値は `busmock_params.h` の値と一致させてある。
- 切替時は種別ごとの通し番号とスイープ間隔の数えを 0 に戻す
  （新しい定義＝新しいストリーム）。全種別共通の送信カウンタ
  （D1／D2）は切替を跨いで継続する。切替回数は統計の
  `pkt_def_switches` で見える。
- 生成されるメッセージの配置は `packet-definition.md` の仮定義に
  従う（データ部 D0=種別＋通し番号、D1/D2=送信カウンタ、残りは
  payload_pattern。案Bでは通し番号の下位4ビットが D1 上位ニブルを
  共用）。生成は IRQ0 の書出スロットで、PCからの書出待ちが無い
  ときに行われる。`msg_words` は論理長で、物理転送は従来どおり
  7ワード固定（余りは 0）。

PCから定義を送る最小例：

```python
# pkt_def_send.py -- 定義を1回送る（定期送信は while + sleep で）
import socket, struct

DEF = struct.pack("<12H",
                  0xDF10, 1,   # magic, version
                  7,           # msg_words
                  0,           # kind_format: 0=案A
                  0xC, 0x8,    # kind_reply, kind_sweep
                  8,           # sweep_interval
                  0,           # hdr_words
                  0,           # payload_pattern: 0=増分
                  0, 0, 0)     # reserved
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.sendto(DEF, ("192.168.1.201", 50022))
```

将来シミュレータ化したときの対応：この定義データグラムの役どころは、
`protocol.md` v0.3 では LOAD（生成するメッセージ列そのものの投入）と
SET_PARAM_ALL／SET_PARAM_ONE（パッキング形式・スイープ間隔・ヘッダ
ワード数などの設定）に分かれて担われる。`pkt_def_t` の項目は
`busmock_params_t` の kind_format／sweep_interval／hdr_words 等に
そのまま対応づく。

## UDPテストフレーム（本テスト専用、双方向で同じ形）

`protocol.md` v0.3 のフレーム（0xAA55…）とは**別物**。疎通専用の
最小形式で、計20バイト、little-endian。

| オフセット | 内容 |
|---|---|
| 0 | マジック u16 = 0x4354（"CT"） |
| 2 | 通しカウンタ u32（基板側が送信時に1ずつ増加） |
| 6 | バスメッセージ 7ワード（u16×7） |

## PC側サーバとの対応

- 基板の宛先は `comm_board_ra8p.h` の仮置き：**192.168.1.100、
  UDPポート 50021**（送受信共用）。基板自身のIPは .201 に変更する
  前提（サンプル ch0 の .200 のままだと相手基板と衝突する）。
- PC側は同じポートで受けるだけのテストサーバでよい。下記は受信を
  表示し、そのまま送り返す（エコー）最小例。エコーすれば、基板側で
  「UDP送信数とバス書出数が並んで増える」ことが確認できる。

```python
# comm_test_server.py -- 受けて表示し、そのまま送り返す
import socket, struct

PORT = 50021
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("0.0.0.0", PORT))
print(f"listen UDP {PORT}")
while True:
    data, addr = sock.recvfrom(2048)
    if len(data) == 20:
        magic, seq = struct.unpack_from("<HI", data, 0)
        words = struct.unpack_from("<7H", data, 6)
        print(f"from {addr} magic=0x{magic:04X} seq={seq} words="
              + " ".join(f"{w:04X}" for w in words))
    else:
        print(f"from {addr} len={len(data)} (not a comm-test frame)")
    sock.sendto(data, addr)  # エコー：基板はこれを受けてバスへ書き出す
```

- PCから任意の7ワードを送り込みたい場合は、マジック 0x4354＋
  適当なカウンタ＋7ワード（計20バイト、little-endian）を
  基板（.201:50021）宛てに送ればよい。

## ファイル構成

| ファイル | 役割 |
|---|---|
| `comm_test_core.h/.c` | ハード非依存：フレーム整形（build/parse）、統計の型、パケット定義（`pkt_def_t` の検証・pending/active切替・生成）。ホストgccで構文＋テスト確認済み |
| `comm_board_ra8p.h/.c` | FSP隔離層：IRQ0開始、バス読出／書出（固定アドレス仮置き）、FreeRTOS+TCPソケット（送受別＋定義受信用50022） |
| `comm_test_ra8p.c` | グルー：IRQ0コールバック（取込＋書出＋定義生成）、UDP送信タスク、UDP受信タスク（定義ポートの兼務ポーリング含む）、キュー生成、統計保持。冒頭コメントに configuration.xml 側の必要設定を明記 |

## サンプルプロジェクトへの組み込み

土台は AN2018 `ether_sample_ch0`（FSP V6.2.0／FreeRTOS+TCP）。
詳細は `comm_test_ra8p.c` 冒頭コメント参照。要点：

1. スレッド2本（`comm_udp_tx_thread_entry`／`comm_udp_rx_thread_entry`、
   優先度4目安）をコンフィギュレータで追加
2. 外部割込み IRQ0＝P400、インスタンス名 `g_sector_irq`、
   Callback＝`comm_test_irq0_callback`
3. 外部バス CS領域（SRAM・非同期）を設定
4. 自局IPを 192.168.1.201 に変更
5. includeパスに親フォルダ（`bus-mock-bench/`）を追加
   （`busmock_params.h` の参照用）
6. `hal_entry` から `comm_test_init()`、リンクアップ時に
   `comm_test_net_up()` を呼ぶ

## 未確定（仮置き）

- バス読出／書出アドレス：CS0=0x80000000 ベースの仮置き（P-14）。
  読出口・書出口が同一アドレスかも未確認
- サーバIP／ポート：192.168.1.100:50021 仮置き（ベンチLAN計画で確定）
- IRQ0の極性・検出条件は相手（RA8D側セクタ通知波形）に合わせる

## 検証状態

- `comm_test_core.c`：gcc `-std=c99 -Wall -Wextra` 構文確認＋
  フレーム往復のホストテスト合格。パケット定義についてもホスト
  テスト合格（既定値ストリーム＝リプライ×8→スイープ、定義切替が
  次のメッセージから丸ごと変わること、境界でのみ切り替わること、
  pending上書き＝最新優先、案Bの通し番号往復、hdr_words のずれ、
  不正な定義の却下）
- `comm_board_ra8p.c`／`comm_test_ra8p.c`：FSP／FreeRTOSスタブで
  構文確認のみ（パケット定義の配線追加後も警告なし）。
  **実FSPでのビルドは未実施**（この環境にFSPなし）
