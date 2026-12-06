#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""C# クラス/メソッドの機械抽出（BusSim 開発資産一覧 用）

行単位の正規表現による近似抽出。クラス宣言とメソッド宣言
（アクセス修飾子付き）を対象とする。プロパティ・ラムダ・
ローカル関数は対象外（資産一覧ではその旨を明記する）。

使い方: python3 extract_cs_methods.py file1.cs [...]
出力CSV列: file,line,kind(class/method),name,detail
"""
import re
import sys
import csv

CLASS_RE = re.compile(
    r"^\s*(?:public|internal|private|protected|static|sealed|abstract|partial|file|\s)*?"
    r"(?:class|record|interface|struct|enum)\s+([A-Za-z_]\w*)")
CTOR_RE = re.compile(
    r"^\s*(?:public|private|protected|internal)\s+(?:static\s+)?"
    r"([A-Z][A-Za-z_]\w*)\s*\(([^)]*)\)")
METHOD_RE = re.compile(
    r"^\s*(public|private|protected|internal)\s+"
    r"(?:static\s+|async\s+|virtual\s+|override\s+|sealed\s+|new\s+)*"
    r"([A-Za-z_][\w<>\[\],\?\s\.\(\)]*?)\s+([A-Za-z_]\w*)\s*\(([^)]*)\)")


def main():
    w = csv.writer(sys.stdout)
    w.writerow(["file", "line", "kind", "name", "detail"])
    for path in sys.argv[1:]:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.read().split("\n")
        for i, ln in enumerate(lines, 1):
            m = CLASS_RE.match(ln)
            if m:
                w.writerow([path, i, "class", m.group(1), ln.strip()[:100]])
                continue
            # 複数行に折り返したシグネチャを連結してから照合する
            joined = ln
            j = i
            while (joined.count("(") > joined.count(")")) and j < len(lines):
                j += 1
                joined += " " + lines[j - 1].strip()
            # 戻り値型だけの行＋次行にメソッド名が来る折り返しにも対応
            if (not METHOD_RE.match(joined) and not CTOR_RE.match(joined)
                    and j < len(lines)
                    and re.match(r"^\s*(public|private|protected|internal)\b", joined)
                    and re.match(r"^\s*[A-Za-z_]\w*\s*\(", lines[j])):
                j += 1
                joined += " " + lines[j - 1].strip()
                while (joined.count("(") > joined.count(")")) and j < len(lines):
                    j += 1
                    joined += " " + lines[j - 1].strip()
            m = METHOD_RE.match(joined)
            if m:
                name = m.group(3)
                if name in ("if", "while", "for", "foreach", "switch", "catch"):
                    continue
                w.writerow([path, i, "method", name,
                            (m.group(2).strip() + " (" +
                             " ".join(m.group(4).split()) + ")")[:120]])
                continue
            m = CTOR_RE.match(joined)
            if m:
                w.writerow([path, i, "method", m.group(1),
                            "(constructor) (" +
                            " ".join(m.group(2).split()) + ")"])


if __name__ == "__main__":
    main()
