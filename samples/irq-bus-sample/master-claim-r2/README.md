# claim-r2（マスタ側のみの改訂、2026-12-02）

claim-r1 からの差分。RA8D 側は claim-r1 のまま（変更なし）。

## 変更内容（RA8P bus_reader_thread_entry.c）

あるべきシーケンス図に合わせて2点を変更した。

1. **UC7（VALID_B フロー制御）**：B 送信の VALID_B 待ちを、500 ms タイムアウトで停止する形から、フロー制御（スレーブの受信リングに空きが戻るまで待ち、戻れば再開する）へ変更した。待ちの間も照合（verify_consume）は回り、最長待ちは maxwB に記録する。この変更により B 送信経路では to_b は増えず、送信の失敗による停止はなくなった。
2. **UC4（B の再試行）**：B のスケジューリングを、リプライブロックの後だけでなくステータスブロックの後にも行う形に変更した（「次の Aブロックの後に再試行」を Aブロック全般に合わせた）。

## ビルド記録（claim-r3 + CR 修正、2026-12-03 夕）

CR-01（調停の2段階確定化、変更仕様書 §14）、CR-02（照合境界の一致）、中程度の指摘3件（譲りカウンタ bYld、終了時照合、報告バッファ 640 バイト＋送信長制限）、CR-04（停止ガードの Tick 差分化、同 §15）を適用したツリーの正式ビルド記録。以下の記録が現行であり、下の claim-r3 の記録は履歴として残す。

- マスタ（RA8P）：プロジェクト `ws_claim2_p\ap_ra8p_0a_ether_sample_ch0`、Debug 構成、FSP 6.2.0。正式ビルド 0 errors（警告は FSP 側 r_rmac_phy.c の既存1件のみ）。
  - ELF `ap_ra8p_0a_ether_sample_ch0.elf`、1,933,948 B、SHA-256 `EE213AF73BD03BA87C4E28FE1D34E95F1B82D7CD67BD616914C593C46E2A57A8`
- スレーブ（RA8D）：プロジェクト `ws_claim_d\ap_ra8d_0a_ether_sample`、Debug 構成、FSP 5.1.0。正式ビルド 0 errors（警告は既存5件のみ、変更した5ファイルに警告なし）。
  - ELF `ap_ra8d_0a_ether_sample.elf`、1,196,056 B、SHA-256 `42D40AC6E81BAEFF52EFA3CB1998E9B22571DF8F19FBDBC1C62C44A69AA1212E`
- 反映したファイルは5件（bus_reader_thread_entry.c、sample_bus.h、sample_bus.c、b3_report.c、sample_present.c）。プロジェクト内コピーと VM ソースの SHA-256 一致を確認済み。差し替え前のコピーはベンチ PC の `bussim-remote\claim-cr-prebuild-backup-2026-12-03\` に保管。
- 実機確認は未実施（RA8P のイーサネット不具合の調査が先）。

## ビルド記録（claim-r3、2026-12-03、履歴）

claim-r3 マージ後のツリーの正式ビルド記録。下の claim-r2 の記録とともに履歴として残す。

- マスタ（RA8P）：プロジェクト `ws_claim2_p\ap_ra8p_0a_ether_sample_ch0`、Debug 構成、FSP 6.2.0。正式ビルド 0 errors。
  - ELF `ap_ra8p_0a_ether_sample_ch0.elf`、1,932,884 B、SHA-256 `387D3E1DE7C633EBC6CBE00A0FE364E669A15FEF0E627F1E733E3E724F57B24F`
- スレーブ（RA8D）：プロジェクト `ws_claim_d\ap_ra8d_0a_ether_sample`、Debug 構成、FSP 5.1.0。正式ビルド 0 errors。
  - ELF `ap_ra8d_0a_ether_sample.elf`、1,191,212 B、SHA-256 `330571EC7AEA7463D163285475E6427DA042DE7C77290062A977D366FFFE564C`
- 実機確認は別途（未実施）。

## ビルド記録（claim-r2、2026-12-02、履歴）

- RA8P（FSP 6.2.0）クリーンビルド：0 errors、1 warning（FSP 側 r_rmac_phy の既存警告）。
- ELF 1,932,028 B、SHA-256 `678554ccd2011e402146f8c610d8aeec5dac05eeeb29773b680013f58534da7`
- SREC 232,848 B、SHA-256 `5d9c5b94602d1fe4e7f0c365c2b568ec66511026932552c684b4f16082f1ee53`
- ベンチ PC に `ap_ra8p_irq_bus_sample_claim-r2.srec`／`.elf` として配置した。
- 実機確認は別途（合格目安は変更仕様 §10。ただし VALID_B 待ちの扱いは本改訂でフロー制御になったため、フェーズ2・3でリング満杯側の待ちが発生しても halt しないことが観測点になる）。
