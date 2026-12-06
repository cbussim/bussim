# BusSim 開発資産一覧 集計ツール

`bussim-asset-inventory-2026-11-16`（開発資産一覧）の定量集計を再実行するためのスクリプト群です。

## 使い方

```sh
# 行数集計（納品ZIPを展開したツリーに対して実行する）
python3 count_lines.py sim /path/to/BusSim-SimBody-Source-2026-11-16-r11  > counted_sim.csv
python3 count_lines.py pc  /path/to/BusSim-PC-Source-2026-11-15-r7       > counted_pc.csv

# C関数定義の抽出（既存の人手検証済み関数一覧との差分検出）
python3 extract_c_functions.py <対象.c ...>

# C#クラス／メソッドの抽出
python3 extract_cs_methods.py <対象.cs ...>
```

## 行数ルール（count_lines.py の定義）

- 総行数：物理行数。
- 実コード行：コメント除去後に空白以外の文字が残る行。
  - C系（.c/.h/.cs）：文字列・文字リテラルを考慮して `/* */` と `//` を除去。
  - Python/Shell：`#` コメントを除去（文字列中の `#` は誤判定し得る）。
  - XAML：`<!-- -->` を除去し、非空・非コメント行を実コード行相当とする。
  - 設定類（.ld/.xml/.csproj 等）：総行数と非空行のみ（実コード行の対象外）。
- 分類（RA8D本体／PCアプリ／ホスト支援・ツール／試験コード／生成相当・外部／ビルド・設定／除外）は、スクリプト内の分類ルールで納品ツリーの相対パスに対して判定する。

## 注意

- 抽出系スクリプトは機械的な近似です。関数一覧の正は、人手検証済み資料と突き合わせた資産一覧同梱のCSVとします。
- 集計対象の境界は納品ZIPの展開ツリーです。ワークスペースに存在するだけの外部資産（FSPパック、+TCP配布物等）は数えません。
