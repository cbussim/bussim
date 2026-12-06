#!/bin/sh
# test_log_analyze.sh - log_analyze の正常系・異常系回帰
#
# 2026-11-19 追加（ChatGPT 独立レビューの指摘への対応）：
#  A. 宣言長 5000 のフレーム → 上限検査でエラー終了（ASan 無検出）
#  B. EXECLOG の件数とペイロード長の不整合 → エラー終了
#  C. 提示の予定・実行時刻が非単調 → 数値を出さずエラー終了
#  D. 正常系：標準900の記録（build/el900.bin があれば）→ 正常終了
#
# 使い方： sh fw-transfer/test_log_analyze.sh
set -u
cd "$(dirname "$0")"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

gcc -g -O1 -fsanitize=address,undefined -Wall -I ../fw-engine -I . \
    -o "$TMP/log_analyze" log_analyze.c seq_codec.c || exit 1

python3 - "$TMP" <<'EOF'
import struct, sys
tmp = sys.argv[1]

def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 \
                else (crc << 1) & 0xFFFF
    return crc

def frame(ftype, payload):
    body = bytes([ftype]) + struct.pack('<H', len(payload)) + payload
    return b'\xAA\x55' + body + struct.pack('<H', crc16(body))

def logrec(ev_id, action, sched, exe):
    r = bytearray(40)
    struct.pack_into('<I', r, 0, ev_id)
    r[5] = action          # EV_PRESENT=1
    struct.pack_into('<Q', r, 8, sched)
    struct.pack_into('<Q', r, 16, exe)
    return bytes(r)

# A: 宣言長 5000（上限 4096 超過）。中身は読まれずに弾かれること
with open(tmp + '/bad_oversize.bin', 'wb') as f:
    f.write(b'\xAA\x55\x36' + struct.pack('<H', 5000) + b'\x00' * 5002)

# B: 件数=3 と宣言しながらレコードは1件分だけ（長さ不整合）
payload = struct.pack('<IH', 0, 3) + logrec(1, 1, 1000, 1000)
with open(tmp + '/bad_count.bin', 'wb') as f:
    f.write(frame(0x36, payload))

# C: 提示が2件、予定・実行とも降順（非単調）
payload = struct.pack('<IH', 0, 2) \
    + logrec(1, 1, 2000, 2000) + logrec(2, 1, 1000, 1000)
with open(tmp + '/bad_order.bin', 'wb') as f:
    f.write(frame(0x36, payload))
EOF

pass=0; fail=0
check() {  # $1=名前 $2=期待(0/2) $3=ファイル $4=禁止文字列(任意)
    out=$("$TMP/log_analyze" "$3" 2>"$TMP/err"); rc=$?
    if [ -n "${4:-}" ] && printf '%s' "$out" | grep -q "$4"; then
        echo "FAIL: $1 (forbidden output '$4' present)"; fail=$((fail+1)); return
    fi
    if grep -q 'sanitizer' "$TMP/err"; then
        echo "FAIL: $1 (sanitizer report)"; fail=$((fail+1)); return
    fi
    if [ "$rc" -eq "$2" ]; then echo "PASS: $1"; pass=$((pass+1));
    else echo "FAIL: $1 (exit $rc, expected $2)"; fail=$((fail+1)); fi
}

check "A oversize frame rejected"  2 "$TMP/bad_oversize.bin"
check "B count/length mismatch"    2 "$TMP/bad_count.bin"
check "C non-monotone aborts"      2 "$TMP/bad_order.bin" "peak arrival backlog"

if [ -f build/el900.bin ]; then
    out=$("$TMP/log_analyze" build/el900.bin 2>/dev/null); rc=$?
    if [ "$rc" -eq 0 ] && printf '%s' "$out" | grep -q 'records=6213' \
       && printf '%s' "$out" | grep -q 'presents=3037'; then
        echo "PASS: D standard-900 log analyses cleanly"; pass=$((pass+1))
    else echo "FAIL: D standard-900 log (exit $rc)"; fail=$((fail+1)); fi
else
    echo "SKIP: D (build/el900.bin not present)"
fi

echo "test_log_analyze: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
