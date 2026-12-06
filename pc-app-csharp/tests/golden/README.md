# 黄金データ（C 実装とのバイト単位一致試験用）

生成：2026-11-13、fw-transfer の C 実装から生成。

## event-record.hex / execlog-record.hex
make_golden.c（seq_rec_pack／seq_logrec_pack を呼ぶだけの
プログラム）で、全フィールドに互いに異なる値を入れた
1件を符号化した結果。

イベント記録の入力値：
ev_id=0x11223344, seq_id=0xAB, time_kind=REL(1),
action=PRESENT(1), cond=SERVED_GE(1),
time=0x0102030405060708, region=0x3344, prov=2,
offset=0x11223344, length=7, target=0x55667788,
aux=0x99AABBCC, src_ref=0x0BADF00D,
cond_val=0xFEDCBA9876543210

実行記録の入力値：
ev_id=0x11223344, seq_id=0xAB, action=PRESENT(1),
result=1, prov=2, scheduled=0x0102030405060708,
executed=0x1112131415161718, delay=-123456789,
src_ref=0x0BADF00D

## frames-250-c.bin
C 側 pc_send（--targets 250、既定シード）のフレーム列。
C# 側の試験は、これを解析してプロジェクトモデルへ戻し、
BuildTransfer で再構築した列がバイト単位で一致することを
確認する（往復一致試験）。
