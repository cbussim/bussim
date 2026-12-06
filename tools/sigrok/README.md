# sigrok — バスの信号の証跡 (ベンチ側の道具)

RA8D と相手側の間のバス信号を、ロジックアナライザで受動的に記録し、
証跡として残すための道具立て。RA8D には何も載せない
（周囲を補強する形）。

## 役割分担

- sigrok (libsigrok / sigrok-cli): 取得と記録の本体 (OSS)。
- PulseView: sigrok の GUI。波形の表示と確認に使う (OSS)。
- 記録は .sr 形式で保存し、セッションの証跡として扱う。
  必要に応じて CSV / VCD へ書き出して照合に使う。

## 取得の対象 (バスの主な線)

- データ線 D0–D15（提示中だけ出力される）
- FLAG (P509、提示中 Low)
- RD (PA01、相手側の読み出し)
- WR (PA10)
- セクタ (P206)

プローブは信号線に高インピーダンスで当てる。通信に参加しないので、
測定が通信そのものを変えない。

## 使い方の例 (ベンチPC / Linux)

```
# 接続したアナライザの確認
sigrok-cli --scan

# 取得 (ドライバとチャネル指定は実機のアナライザに合わせる)
sigrok-cli --driver <driver> --channels D0,D1,D2 \
    --config samplerate=10m --samples 1000000 \
    --output-file bench-capture.sr

# 保存した記録の要約
sigrok-cli --input-file bench-capture.sr --show
```

## BusSim との関係

- バス波形の実測は、仕様 (パラメータ表) への適合確認と、提示・読みの
  タイミングの切り分けに使う。VM では取得できない (実機とアナライザが
  要る) ため、このフォルダは手順と位置づけの記録に留める。
- LAN側の通信ログは Wireshark 側 (tools/wireshark) が担う。
