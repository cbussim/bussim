# wireshark — BusSim 転送プロトコルのディセクタ

LAN側の通信ログを、Wireshark / tshark でそのまま読める形にする。

## 中身

- `bussim_seq.lua`: BusSim 転送プロトコル（UDP 5000）の Lua ディセクタ。
  フレーム（同期 AA 55、種別、長さ、CRC16）を解釈し、SEQ のサブ種別
  （BEGIN/DATA/RDATA/END）と、EXECLOG の記録（イベントID、動作、
  結果、予定/実行時刻、遅延）をフィールドとして展開する。
  CRC16 の不一致には警告を付ける。

## 使い方

```
# tshark で使う
tshark -X lua_script:bussim_seq.lua -r capture.pcap

# EXECLOG の記録だけを取り出す
tshark -X lua_script:bussim_seq.lua -r capture.pcap \
    -Y bussim -T fields -e bussim.rec.ev_id -e bussim.rec.action \
    -e bussim.rec.result -e bussim.rec.delay

# GUI では、個人プラグインフォルダ (例: ~/.local/lib/wireshark/plugins)
# へ bussim_seq.lua を置く
```

形式の正は `fw-transfer/seqwire.h` と `fw-transfer/seq_codec.c`。
プロトコルを変えたら、このディセクタも合わせて直す。

## 注意（確認済み 2026-12-06）

- tshark を root で実行すると、Wireshark の安全対策で Lua スクリプトが
  実行されず、フレームが通常の UDP のまま表示される。一般ユーザーで
  実行すること（このときの表示は BUSSIM となり、SEQ と EXECLOG が展開される）。
- Wireshark 4.2 の Lua は 5.2 系で、ビット演算子（~, <<, &）が使えない。
  CRC16 は算術演算だけで書いてある。Lua 5.3 以降でもそのまま動く。
