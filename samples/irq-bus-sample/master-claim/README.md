# バスサンプル 使用権改訂版（claim-r1）

変更仕様書 `docs/design/interrupt-bus-sample-change-spec-2026-12-01.md`
の方式を、双方 FIFO 版（fifo-r1）の上に実装した別バージョン。
r5／r6／fifo-r1 は保存してあり、上書きしていない。

## 変更点

- B 方向の開始はマスタ主導。マスタは A ブロックの転送中でない
  ときに CLEAR を Low に保持して使用を宣言し、VALID_A を1回
  確認してから駆動する。VALID_A が High なら宣言を解放して
  A を優先する（宣言回数 bClm）。
- スレーブの提示は、VALID_A を立ててから CLEAR を確認し、
  Low なら IRQ2 を立てずに提示を取りやめる（aAbt）。ブロック
  完了時はデータ線を入力に戻してから VALID_A を落とす。
- フェーズ2のブロック途中挿入は廃止し、B はブロック間だけに
  送る。
- RA8D の受信リングに満杯検出を追加（上書きせず、その語を
  落として rov を数える）。最大占有量は WR コールバックで
  入れた直後に測る。
- ステータスブロックは 11 語（語9 = rov、語10 = aAbt）。
  SMP-REPORT に bClm／rov／aAbt を追加。

## 配線と合格目安

配線はバスサンプルと同じ（CN1 ハーネス＋追加5線）。合格目安は
変更仕様書 §10 のとおり（全フェーズで照合異常 0、halt = 0、
CLEAR 数の照合式が成り立つこと、rov = 0、sFBmx が 32 に張
り付かないこと。aAbt は観測値）。

## ビルド記録（2026-12-01、クリーンビルド、配置はハッシュ照合済み）

- RA8P（FSP 6.2.0）: 0 errors。ELF 1,932,052 B
  `5ea9a6c9…`、SREC 233,088 B `c6f06117…`
  （`ap_ra8p_irq_bus_sample_claim-r1.srec` としてベンチ PC に配置）
- RA8D（FSP 5.1.0）: 0 errors。ELF 1,189,956 B
  `2398430b…`、SREC 162,820 B `44b8ef3e…`
  （`ap_ra8d_irq_bus_sample_claim-r1.srec` としてベンチ PC に配置）
