#!/usr/bin/env python3
# BusSim 工程5 読み取り結果の自動照合（Muse 側）
#  使い方: python3 tools/stage5_collate.py <dtcm.bin> <stage5-readings.log>
#  工程5読み取りスクリプト（A/B/C）の出力を、合格条件と自動で照合する。
#  判定は状態（PASS/FAIL/記録/未判定/未測定）から決める。FAIL または
#  未判定が1つでもあれば総合 PASS にはならず、終了コードも非0を返す。
#  ログ中の値は最後の出現を採用する（再実行で追記された古い記録を
#  拾わない）。ヒープ／スタックは起動完了時点の基準値として「記録」
#  し、工程11.2 の判定とは混ぜない。取得できない必須項目は未判定。
import os
import re
import sys
import time

def io_fail(msg):
    print("COLLATE ERROR: " + msg)
    sys.exit(2)

def block_value(lines, label, pattern, max_lines=3):
    """label を含む最後の行の直後から、別の見出し行に当たるまでの
    ブロック内だけで pattern を探す。値が無い項目に、後続の別項目の
    値を結び付けないための方式"""
    idx = None
    for i, ln in enumerate(lines):
        if label in ln:
            idx = i
    if idx is None:
        return None
    for ln in lines[idx + 1: idx + 1 + max_lines]:
        s = ln.strip()
        if s.startswith('---') or s.startswith('===') or \
                s.endswith(':') and '=' not in s:
            break  # 次の見出しに入ったら、その項目の値は無かったものとする
        m = re.search(pattern, ln)
        if m:
            try:
                return int(m.group(1), 0)
            except ValueError:
                return int(m.group(1))
    return None

def main():
    if len(sys.argv) != 3:
        io_fail("usage: stage5_collate.py <dtcm.bin> <stage5-readings.log>")
    dtcm_path, log_path = sys.argv[1], sys.argv[2]

    rows = []  # (項目, 読み値, 状態) 状態は PASS/FAIL/記録/未判定/未測定

    # --- ファイルの対応づけ（前回のログを今回と誤らない） ---
    try:
        t_dtcm = os.path.getmtime(dtcm_path)
        t_log = os.path.getmtime(log_path)
    except OSError as e:
        io_fail("cannot stat input files: %s" % e)
    stale = t_log < t_dtcm

    # --- DTCM ---
    try:
        dtcm = open(dtcm_path, 'rb').read()
    except OSError as e:
        io_fail("cannot read dtcm.bin: %s" % e)
    if len(dtcm) != 26480:
        rows.append(("DTCM 初期化",
                     "サイズ %d B（26,480 B でない）" % len(dtcm), "FAIL"))
    else:
        nz = [i for i, b in enumerate(dtcm) if b != 0]
        if not nz:
            rows.append(("DTCM 初期化", "全ゼロ（26,480 B）", "PASS"))
        else:
            rows.append(("DTCM 初期化",
                         "非ゼロ %d B（0x%X〜0x%X）" % (len(nz), nz[0], nz[-1]),
                         "FAIL"))

    # --- ログ ---
    try:
        log = open(log_path, encoding='utf-8', errors='replace').read()
    except OSError as e:
        io_fail("cannot read log: %s" % e)

    lines = log.splitlines()
    stage = block_value(lines, "s_boot_stage:", r"\$\d+ = (-?\d+)")
    result = block_value(lines, "s_boot_result:", r"\$\d+ = (-?\d+)")
    shim_state = block_value(lines, "s_boot_shim_status:", r"state = (\d+)")
    net_state = block_value(lines, "s_net_state:", r"\$\d+ = (-?\d+)")
    heap = block_value(lines, "heap minimum-ever-free", r"\$\d+ = (\d+)")

    def judge_row(name, val, ok, fmt=str):
        if val is None:
            rows.append((name, "（ログから読み取れず）", "未判定"))
        else:
            rows.append((name, fmt(val), "PASS" if ok else "FAIL"))

    judge_row("s_boot_stage", stage, stage == 5)
    judge_row("s_boot_result", result, result == 0)
    # s_boot_shim_status は hal_entry がシム起動失敗時にだけ写しを取る
    # 変数で、成功時は 0（NOT_STARTED）のままが正しい姿。LISTENING の
    # 判定は s_net_state で行い、こちらは失敗時の内訳として記録のみ
    # （2026-11-23 初回実施後の訂正。以前は state=2 を合格条件として
    # おり、成功時にも FAIL になる誤りだった）
    if shim_state is None:
        rows.append(("s_boot_shim_status.state（失敗時のみ記録）",
                     "（ログから読み取れず）", "未判定"))
    else:
        rows.append(("s_boot_shim_status.state（失敗時のみ記録、成功時は 0）",
                     str(shim_state), "記録"))
    judge_row("s_net_state（2=LISTENING）", net_state, net_state == 2)

    if heap is None:
        rows.append(("ヒープ最小空き（基準値として記録）",
                     "（ログから読み取れず）", "未判定"))
    else:
        rows.append(("ヒープ最小空き（基準値として記録）",
                     "%d B" % heap, "記録"))

    mac = None
    mac_idx = None
    for i, ln in enumerate(lines):
        if "MAC address" in ln:
            mac_idx = i
    if mac_idx is not None:
        for ln in lines[mac_idx + 1: mac_idx + 5]:
            # e2 studio コンソールの MI 形式保存ではタブが
            # リテラルな \t になるため、空白へ正規化してから探す
            ln = ln.replace("\\t", " ")
            m = re.search(
                r"0x[0-9a-fA-F]+(?:\s*<[^>]*>)?:\s*"
                r"((?:0x[0-9a-fA-F]{2}[\s]+){5}0x[0-9a-fA-F]{2})", ln)
            if m:
                mac = ' '.join(m.group(1).split())
    if mac is not None:
        rows.append(("MAC", mac, "記録"))
    else:
        rows.append(("MAC", "（ログから読み取れず）", "未判定"))

    # --- スタック（スクリプト C 改訂4の出力。最後の出現を採用） ---
    ends = {  # スタック配列シンボルの末端（ELF 28bab1fa のシンボル表で
              # 2026-11-23 に再確認済み。旧 ELF から全て不変だった）
        'hal task':    0x20001000,
        'engine task': 0x20005010,
        'record task': 0x20004010,
        'idle task':   0x22064C28,
        'timer task':  0x220643C0,
    }
    sections = re.split(
        r"--- (hal task|engine task|record task|idle task|timer task)", log)
    bodies = {}
    for i in range(1, len(sections) - 1, 2):
        bodies[sections[i]] = sections[i + 1]  # 後勝ち（最後の記録）
    for name, end in ends.items():
        body = bodies.get(name)
        vals = re.findall(r"\$?\d+ = [^\n]*?(0x[0-9a-fA-F]+)", body) \
            if body else []
        if len(vals) < 2:
            rows.append(("スタック %s（停止時点）" % name,
                         "（ログから読み取れず）", "未判定"))
            continue
        sp, base = int(vals[0], 16), int(vals[1], 16)
        if sp == 0 and base == 0:
            # TCB が全ゼロ＝そのタスクは未生成。使用量の数値は
            # 作らず、未生成であること自体を記録する
            rows.append(("スタック %s（停止時点）" % name,
                         "TCB 未生成（タスクが作られていない）", "未判定"))
        elif not (base <= sp <= end):
            rows.append(("スタック %s（停止時点）" % name,
                         "SP 0x%X が範囲外（先頭 0x%X〜末端 0x%X）"
                         % (sp, base, end), "未判定"))
        else:
            rows.append(("スタック %s（停止時点）" % name,
                         "使用 %d B / 残り %d B" % (end - sp, sp - base),
                         "記録"))
    psp = block_value(lines, "PSP at halt", r"\$\d+ = (0x[0-9a-fA-F]+)")
    if psp is not None:
        rows.append(("PSP（停止時点、実行中タスクの実 SP）",
                     "0x%X" % psp, "記録"))
    else:
        rows.append(("PSP（停止時点、実行中タスクの実 SP）",
                     "（ログから読み取れず）", "未判定"))
    rows.append(("スタック（動的割当てタスク：IP／net／udp_rx／RXHandler／CheckLinkStatus）",
                 "対象外のため未測定（高水位と合わせて工程11.2の測定用ビルドで対応）",
                 "未測定"))

    # --- 総合判定 ---
    print("工程5 読み取り照合結果")
    print("dtcm.bin: %s / log: %s" % (dtcm_path, log_path))
    print("ファイル時刻: dtcm.bin %s / log %s" % (
        time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(t_dtcm)),
        time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(t_log))))
    if stale:
        print("注意: ログが dtcm.bin より古いです。前回のログを今回の結果として"
              "判定している可能性があるため、総合判定は未判定とします")
    for name, val, st in rows:
        print("  [%s] %s: %s" % (st, name, val))
    has_fail = any(r[2] == "FAIL" for r in rows)
    has_unknown = any(r[2] == "未判定" for r in rows)
    if stale or has_fail or has_unknown:
        print("照合: 総合 PASS ではありません（FAIL／未判定／要確認あり）")
        sys.exit(1)
    print("照合: 判定項目はすべて PASS（電流・書込みエラーなしと合わせて工程5判定）")
    sys.exit(0)

if __name__ == '__main__':
    main()
