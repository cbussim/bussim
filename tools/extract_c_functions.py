#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""C 関数定義の機械抽出（BusSim 開発資産一覧 用）

コメント・文字列を除去した上で、「戻り値型 名前(引数) { 」の形をした
関数定義を抽出する。プロトタイプ宣言・関数ポインタ・制御文は除外する。
抽出は機械的な近似であり、資産一覧では既存の人手検証済み一覧と
突き合わせて使う（差分の検出が目的）。

使い方: python3 extract_c_functions.py file1.c [file2.c ...]
出力CSV列: file,line,name,static,ret,args
"""
import re
import sys
import csv
from count_lines import strip_c_comments

KEYWORDS = {"if", "while", "for", "switch", "sizeof", "return", "typedef",
            "else", "do", "case", "struct", "union", "enum"}

DEF_RE = re.compile(
    r"(?m)^[ \t]*((?:[A-Za-z_][\w]*[ \t\*]+)+?)([A-Za-z_]\w*)[ \t]*"
    r"\(([^;{}()]*(?:\([^()]*\)[^;{}()]*)*)\)\s*\{")


def extract(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    lines = strip_c_comments(text.split("\n"))
    clean = "\n".join(lines)
    results = []
    for m in DEF_RE.finditer(clean):
        ret, name, args = m.group(1).strip(), m.group(2), " ".join(m.group(3).split())
        if name in KEYWORDS:
            continue
        if ret.endswith("typedef"):
            continue
        line_no = clean[:m.start()].count("\n") + 1
        is_static = 1 if re.search(r"\bstatic\b", ret) else 0
        results.append([path, line_no, name, is_static, " ".join(ret.split()), args])
    return results


def main():
    w = csv.writer(sys.stdout)
    w.writerow(["file", "line", "name", "static", "ret", "args"])
    for path in sys.argv[1:]:
        for row in extract(path):
            w.writerow(row)


if __name__ == "__main__":
    main()
