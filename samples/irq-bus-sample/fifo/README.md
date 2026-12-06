# バスサンプル 双方FIFO版（fifo-r1）

割込み方式16ビットバス通信評価サンプルの改訂版。POの指示（2026-12-01）で、双方の基板に語FIFOを置いた。設計の詳細は設計書 §10。

## 変えたところ

- FIFOは4つ（各側に送受信1つずつ、深さ32語）。
  - RA8P: A受信FIFO（読み取り段→検証段。検証はVALID待ち・IRQ2待ちの間に走る）、B送信FIFO（ブロックを組成してから送信段が流す）。
  - RA8D: A送信FIFO（ブロックを組成して入れておき、CLEARで1語ずつ出す）、B受信FIFO（従来のWRリング）。
- 満杯のときは既存のVALID/IRQの流れで生成側が止まる（逆圧）。上書き・黙った破棄はしない。バッファフルの専用信号線は新設していない。
- 各FIFOの最大占有量を記録する。RA8P分はSMP-REPORTの fAmx / fBmx、RA8D分はステータスブロックの語7・語8で運び sFAmx / sFBmx に出す。ステータスブロックは9語になった（リプライは7語のまま）。

## 変えていないところ

線上のタイミング（CLEAR 5 ms Low + 2 ms、WR 100 µs + 100 µs、VALID_A語替え 200 µs）、フェーズ構成（60 s / 150 s）、提示間隔（初回 +500 ms、以降完了 +50 ms）、タイムアウト（VALID待ち 500 ms、提示タイムアウト記録 2 s）、LED、レポート周期 5 s、配線（追加5線）。

## ファイル

- ra8p/bus_reader_thread_entry.c — マスタ側（FIFOと検証段を含む）
- ra8p/sample_bus.h / sample_bus.c — 共有カウンタ（FIFO最大占有量を追加）
- ra8p/b3_report.c — SMP-REPORT（fAmx / fBmx / sFAmx / sFBmx を追加、バッファ 256 バイト）
- ra8d/sample_present.c — スレーブ側（A送信FIFO、B受信リングの最大占有量）

ベースは r5（RA8P）/ r6（RA8D）。プロジェクトへの組み込みは従来どおり src へ配置する。

## ビルド記録（2026-12-01、クリーンビルド）

- RA8P（FSP 6.2.0）: 0 エラー、警告1（FSP自身の r_rmac_phy.c）。SREC 233,504 バイト、SHA-256 9447d8d75f83b38afc8cbe43c32e777c45c7e6df2987b57f355f1e0d23cba9c5。格納名 ap_ra8p_irq_bus_sample_fifo-r1.srec。
- RA8D（FSP 5.1.0）: 0 エラー、警告5（メーカーサンプル自身のもの）。SREC 162,052 バイト、SHA-256 a2252cd822757e5c79c84fb35493e80dd005d9019766566f6668eef2462a35b1。格納名 ap_ra8d_irq_bus_sample_fifo-r1.srec。

## 実機確認の合格目安

設計書 §10.2。従来のフェーズ1〜3の目安に加えて、fAmx / fBmx / sFAmx / sFBmx が 1 以上で 32 に張り付かないこと、ステータス解読値が従来どおり増えること。
