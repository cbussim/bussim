#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""BusSim 開発資産一覧 用 行数集計スクリプト

行数ルール（本スクリプトの定義を正とする）:
  - 総行数      : 物理行数（最終行に改行が無くても1行として数える）
  - 空行        : 空白のみの行
  - コメント行  : コメント除去後に空白のみとなる行（コメントだけの行）
  - 実コード行  : コメント除去後に空白以外の文字が残る行
  C系言語（.c/.h/.cs）は文字列リテラル・文字リテラルを考慮して
  /* */ ブロックコメントと // 行コメントを除去する。
  Python/Shell は # コメント（簡易的に文字列内も含め行頭側から処理。
  ただし文字列中の # は誤判定し得るため、該当ファイルは集計表で注記する）。
  XAML は <!-- --> をコメントとして扱い、実コード行=非空・非コメント行とする。
  その他（.ld/.xml/設定類）は総行数と非空行のみを数え、実コード行は「-」とする。

使い方:
  python3 count_lines.py sim  /path/to/simbody-tree   > counted_sim.csv
  python3 count_lines.py pc   /path/to/pc-tree        > counted_pc.csv
出力CSV列: tree,path,category,module,language,total,blank,comment,code
"""
import os
import sys
import csv

C_EXTS = {".c", ".h", ".cs"}
PY_EXTS = {".py"}
SH_EXTS = {".sh", ".ps1"}


def strip_c_comments(lines):
    """C系: 文字列/文字リテラルを考慮してコメントを除去した行リストを返す"""
    out = []
    in_block = False
    for line in lines:
        res = []
        i = 0
        in_str = None  # '"' or "'"
        while i < len(line):
            ch = line[i]
            nxt = line[i + 1] if i + 1 < len(line) else ""
            if in_block:
                if ch == "*" and nxt == "/":
                    in_block = False
                    i += 2
                else:
                    i += 1
                continue
            if in_str:
                res.append(ch)
                if ch == "\\" and nxt:
                    res.append(nxt)
                    i += 2
                    continue
                if ch == in_str:
                    in_str = None
                i += 1
                continue
            if ch == "/" and nxt == "*":
                in_block = True
                i += 2
                continue
            if ch == "/" and nxt == "/":
                break
            if ch in ("\"", "'"):
                in_str = ch
                res.append(ch)
                i += 1
                continue
            res.append(ch)
            i += 1
        out.append("".join(res))
    return out


def strip_hash_comments(lines):
    out = []
    for line in lines:
        idx = line.find("#")
        out.append(line if idx < 0 else line[:idx])
    return out


def strip_xaml_comments(lines):
    out = []
    in_block = False
    for line in lines:
        res = []
        i = 0
        while i < len(line):
            if in_block:
                end = line.find("-->", i)
                if end < 0:
                    i = len(line)
                else:
                    in_block = False
                    i = end + 3
                continue
            start = line.find("<!--", i)
            if start < 0:
                res.append(line[i:])
                break
            res.append(line[i:start])
            in_block = True
            i = start + 4
        out.append("".join(res))
    return out


def count_file(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]
    total = len(lines)
    ext = os.path.splitext(path)[1].lower()
    if ext in C_EXTS:
        stripped = strip_c_comments(lines)
    elif ext in PY_EXTS or ext in SH_EXTS:
        stripped = strip_hash_comments(lines)
    elif ext == ".xaml":
        stripped = strip_xaml_comments(lines)
    else:
        stripped = None
    blank = sum(1 for ln in lines if ln.strip() == "")
    if stripped is None:
        nonempty = sum(1 for ln in lines if ln.strip() != "")
        return total, blank, "", nonempty  # code欄は非空行（参考値）
    code = sum(1 for ln in stripped if ln.strip() != "")
    comment = total - blank - code
    return total, blank, comment, code


# ---------------- 分類ルール（sim ツリー） ----------------
def classify_sim(rel):
    p = rel.replace(os.sep, "/")
    def has(*names):
        return os.path.basename(p) in names
    if p.startswith("fw-engine/"):
        if has("engine.c", "engine.h"):
            return ("RA8D本体", "エンジン", "C")
        if has("test_engine.c", "test_sim_core.c", "test_scan_large.c"):
            return ("試験コード", "エンジン試験", "C")
        return ("ホスト支援・ツール", "エンジン（ホスト）", "C")
    if p.startswith("fw-txn/"):
        if has("test_bus_txn.c"):
            return ("試験コード", "バストランザクション試験", "C")
        return ("RA8D本体", "バストランザクション", "C")
    if p.startswith("fw-ra8d-backend/"):
        if p.startswith("fw-ra8d-backend/test/") or p.startswith("fw-ra8d-backend/stubs/"):
            return ("試験コード", "バックエンド試験・支援", "C")
        return ("RA8D本体", "RA8Dバックエンド", "C")
    if p.startswith("fw-transfer/ra8d_app/"):
        base = os.path.basename(p)
        if base.startswith("test_"):
            return ("試験コード", "装置アプリ試験", "C")
        if p.startswith("fw-transfer/ra8d_app/shim_host_stubs/"):
            return ("試験コード", "装置アプリ試験・支援", "C")
        if has("app_run.c"):
            return ("ホスト支援・ツール", "装置アプリ（ホストハーネス）", "C")
        return ("RA8D本体", "装置アプリ・LANグルー", "C")
    if p.startswith("fw-transfer/"):
        base = os.path.basename(p)
        if base.startswith("test_"):
            return ("試験コード", "転送試験", "C")
        if has("seqgen.c", "seqgen.h", "seq_codec.c", "seq_codec.h",
               "seq_validate.c", "seq_validate.h", "table_builder.c",
               "table_builder.h", "seqwire.h"):
            return ("RA8D本体", "転送（装置側）", "C")
        return ("ホスト支援・ツール", "転送（ホスト）",
                "Python" if p.endswith(".py") else "C")
    if p.startswith("ra8d-sim-fsp/"):
        if p.startswith("ra8d-sim-fsp/ra_gen/") or p.startswith("ra8d-sim-fsp/ra_cfg/fsp_cfg/") \
           or p.startswith("ra8d-sim-fsp/ra/"):
            return ("生成相当・外部", "FSP生成相当", "C")
        if has("hal_data.h", "vector_data.c", "vector_data.h", "iodefine.h"):
            return ("生成相当・外部", "FSP生成相当", "C")
        if has("FreeRTOSConfig.h", "FreeRTOSIPConfig.h", "memory_regions.ld",
               "configuration.xml", "Makefile"):
            return ("ビルド・設定", "FSPプロジェクト設定", "設定")
        return ("RA8D本体", "FSPプロジェクト・アプリ", "C")
    return None


# ---------------- 分類ルール（pc ツリー） ----------------
def classify_pc(rel):
    p = rel.replace(os.sep, "/")
    if p.endswith((".csproj", ".sln", ".vcxproj")):
        return ("ビルド・設定", "VSプロジェクト", "設定")
    if p.startswith("fw-engine/") or p.startswith("fw-transfer/"):
        return ("除外（重複複製）", "PCパッケージ同梱のC複製", "C")
    if p.startswith("local-nuget-feed/"):
        return ("除外（外部バイナリ）", "ローカルNuGetフィード", "バイナリ")
    if p == "nuget.config":
        return ("ビルド・設定", "NuGet設定", "設定")
    if p.startswith("pc-app-csharp/src/BusSim.Core/"):
        return ("PCアプリ", "Core", "C#")
    if p.startswith("pc-app-csharp/src/BusSim.App/"):
        return ("PCアプリ", "App（WPF）", "XAML" if p.endswith(".xaml") else "C#")
    if p.startswith("pc-app-csharp/src/BusSim.Cli/"):
        return ("PCアプリ", "Cli", "C#")
    if p.startswith("pc-app-csharp/tests/"):
        if p.endswith(".cs"):
            return ("試験コード", "C#試験", "C#")
        return None
    if p.startswith("pc-app-csharp/native/"):
        if os.path.basename(p).startswith("test_"):
            return ("試験コード", "ネイティブ試験", "C")
        if p.endswith((".c", ".h")):
            return ("PCアプリ", "ネイティブライブラリ", "C")
        return ("ビルド・設定", "ネイティブビルド", "設定")
    return None


TARGET_EXTS = C_EXTS | PY_EXTS | SH_EXTS | {
    ".xaml", ".csproj", ".sln", ".vcxproj", ".ld", ".xml", ".config",
    ".nupkg",
}
TARGET_NAMES = {"Makefile", "nuget.config"}


def main():
    tree_kind, root = sys.argv[1], sys.argv[2]
    classify = classify_sim if tree_kind == "sim" else classify_pc
    w = csv.writer(sys.stdout)
    w.writerow(["tree", "path", "category", "module", "language",
                "total", "blank", "comment", "code"])
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for fn in sorted(filenames):
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, root)
            ext = os.path.splitext(fn)[1].lower()
            if ext not in TARGET_EXTS and fn not in TARGET_NAMES:
                continue
            cls = classify(rel)
            if cls is None:
                continue
            category, module, lang = cls
            if lang == "バイナリ":
                w.writerow([tree_kind, rel.replace(os.sep, "/"), category,
                            module, lang, "", "", "", ""])
                continue
            total, blank, comment, code = count_file(full)
            w.writerow([tree_kind, rel.replace(os.sep, "/"), category,
                        module, lang, total, blank, comment, code])


if __name__ == "__main__":
    main()
