# 割込み方式16ビットバス通信 評価サンプル

設計書: `docs/design/interrupt-bus-sample-design-2026-11-30.md`

最終システムの通信アーキテクチャ（通信制御層＋ハードウェア制御
層）の成立性を、AP-RA8D-0A（FPGA模擬側・スレーブ）と
AP-RA8P-0A（バスマスタ）の2枚で確認する評価サンプル。ブロック
転送（先頭だけIRQ通知、語ごとにVALIDと能動クリア）、方向ごとに
独立した状態、リプライ転送途中の逆方向挿入までを含む。データの
符号化は評価用アプリ側のダミー設計であり、通信層は内容に依存
しない。

## 収録物

メーカーサンプルプロジェクトへの追加・変更分だけを収録する
（プロジェクト全体はメーカー配布物）。

- `ra8p/` — 土台: Alpha Project イーサネットサンプル ch0
  （FSP 6.2.0）。`configuration.xml`（IRQ0／IRQ2モジュール追加）と
  `src/` 追加・差し替え分（sample_bus、bus_reader_thread_entry、
  b3_report）。
- `ra8d/` — 土台: Alpha Project イーサネットサンプル
  （FSP 5.1.0）。`configuration.xml`（CLEAR用IRQ3／WR用IRQ4モ
  ジュール追加）と `src/` 追加・差し替え分（sample_present、
  net_thread_entryはスレーブ処理呼び出し1行の追加）。

## ビルドと検証（2026-11-30、4版 r5）

- RA8P側: e² studio v2025-10／FSP 6.2.0、Clean Build、0 errors
  （警告1件はメーカー提供部 FSP のもの）。ELF 1,929,000 B、
  SHA-256
  DF70189AA6CC41C37286EFD9B991E3E36F3C9BB1E7FF8E75BC00D909BEC26F73。
- RA8D側: e² studio v2023-10／FSP 5.1.0、Clean Build、0 errors。
  ELF 1,186,512 B、SHA-256
  5FD721161512A8E629E3AEE3F5FB5D0BC3C1E550CCFD8C62C0D89EE788D8A01C。
- RA8D側 r6（5版、2026-11-30 18:06）: r5にモニタLED表示を追加
  （MON1 = P809 は16語で反転、MON2 = P813 は動作中点灯。変更は
  RA8D側のみ、RA8P側は r5 のまま）。Clean Build、0 errors。
  ELF 1,186,832 B、SHA-256
  0BA92F40684CD84ADAD9C613616648F316C8244B5CA8FB27C48306056B0EA048。
  SREC はベンチPCに `ap_ra8d_irq_bus_sample_r6.srec` として配置。
- 実機の動作確認は未実施（2026-11-30 19時頃に実施予定）。
