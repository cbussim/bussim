# pymodes — Mode S デコード確認ツール

BusSim のテストデータの作成と検証の層で使う道具。Mode S メッセージ
（質問信号 UF／応答 DF）のデコードを、品質の確かめられた OSS である
pyModeS に任せる。

## 位置づけ

- BusSim のバス上のワード列は BusSim の内部形式であり、このツールは
  バスの確認には使わない。
- 担うのは、投入データの中身になる Mode S メッセージそのものの確認。
  実データや公開資料に基づいてテストデータを作るとき、そのメッセージが
  何を言っているか（形式、ICAO アドレス、コールサイン、質問者コード等）を
  読み解き、作ったデータが意図どおりか照合する。
- pyModeS 3.7.0 は質問信号のデコードに対応する（UF11 オールコール、
  UF4/5/20/21 の選択質問）。応答側は DF17（ADS-B）や DF20/21 等。

## 導入

pyModeS はオール Python で依存パッケージがない。Windows でも
そのまま動く。

```
pip install -r requirements.txt
```

## 使い方

```
# 応答メッセージ (1行1件の16進) を読む
python3 modes_decode.py messages.txt
echo 8D4840D6202CC371C32CE0576098 | python3 modes_decode.py

# 質問信号として読む
python3 modes_decode.py --uplink interrogations.txt

# 機械可読な形 (JSON Lines)
python3 modes_decode.py --json messages.txt

# 自己確認 (公開資料の例題で判定する)
python3 modes_decode.py --selftest
```

自己確認の例題は、公開資料 The 1090 Megahertz Riddle（Junzi Sun）の
DF17 メッセージ（ICAO 4840D6、コールサイン KLM1023）を使う。
