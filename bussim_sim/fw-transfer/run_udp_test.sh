#!/bin/sh
# 段階5：UDP 実転送の往復試験（ホスト・ループバック）
#  900件・250機で EXECLOG を解析し、保存基準と一致すること
#  異常系：DATA フレームの破損は UDP 越しでも拒否されること
set -u
cd "$(dirname "$0")"
B=build
mkdir -p $B
CC="cc -std=c99 -Wall -Wextra -O1 -I. -I../fw-engine"
# 実 UDP 版（ビルド確認。この環境では sendto が EPERM で実行不可）
$CC -o $B/pc_send_inet pc_send.c seq_sender.c seq_codec.c seqgen.c \
    udp_io.c || exit 1
$CC -o $B/app_run_inet ra8d_app/app_run.c ra8d_app/ra8d_sim_app.c \
    seq_run.c table_builder.c seq_codec.c udp_io.c \
    ../fw-engine/engine.c ../fw-engine/backend_host.c || exit 1
echo "PASS: inet UDP build"
# 試験用代替（AF_UNIX データグラム。同一コード経路で往復を実行）
$CC -DUDP_IO_UNIX -o $B/pc_send pc_send.c seq_sender.c seq_codec.c \
    seqgen.c udp_io.c || exit 1
$CC -DUDP_IO_UNIX -o $B/app_run ra8d_app/app_run.c ra8d_app/ra8d_sim_app.c \
    seq_run.c table_builder.c seq_codec.c udp_io.c \
    ../fw-engine/engine.c ../fw-engine/backend_host.c || exit 1
$CC -o $B/log_analyze log_analyze.c seq_codec.c ../fw-engine/engine.c || exit 1
echo "transport: AF_UNIX datagram substitute (UDP sendto blocked here)"

fail=0
check() { # name expected_file file
    if grep -q "$2" "$3"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi
}

run_case() { # port targets rate logprefix replies
    rm -f "$4-app.log" "$4-pc.log" "$4-execlog.bin" "$4-analysis.txt"
    $B/app_run --port "$1" --rate "$3" --idle-ms 20000 > "$4-app.log" 2>&1 &
    pid=$!
    sleep 1
    $B/pc_send --udp 127.0.0.1:"$1" --reply-port $(( $1 + 100 )) \
        --targets "$2" --replies "$5" \
        --execlog-out "$4-execlog.bin" > "$4-pc.log" 2>&1
    pc_rc=$?
    wait $pid; app_rc=$?
    $B/log_analyze "$4-execlog.bin" > "$4-analysis.txt" 2>&1
    echo "case targets=$2 replies=$5: pc_rc=$pc_rc app_rc=$app_rc"
    [ $pc_rc -eq 0 ] || fail=1
    [ $app_rc -eq 0 ] || fail=1
}

# 900件ケースは1機あたり3回に固定する：6回（SPEC-189 §3.2）の
# 全表シナリオはイベント 12,289 件で装置テーブル 6,400 件を超え、
# 装置経路では成立しない（6回・900件の装置経路はテンプレート
# 方式が担う）。250機ケースは6回が正本（件数は定義から：
# 提示 250×6＋(250×6)/8＝1,687、記録 2×1,687＋139＝3,513、
# 供給語数 1,687×7＝11,809。ok/late/最大遅延は基準実行の値）
run_case 6110 900 0.14 $B/udp900 3
check "900: analysis summary" \
  "presents=3037 irq_set=128 wait_served=3037 mark=8 end=3 late=7" \
  $B/udp900-analysis.txt
check "900: max delay" "max delay = 264 us" $B/udp900-analysis.txt
check "900: app metrics" \
  "presents=3037 ok=3030 late=7 contention=0 other=0 underrun=0 max_delay=264 served=21259" \
  $B/udp900-app.log
check "900: logsummary" "logsummary total=6213" $B/udp900-pc.log
check "900: logsummary no drop" "dropped=0" $B/udp900-pc.log

run_case 6120 250 0.14 $B/udp250 6
check "250: analysis summary" \
  "presents=1687 irq_set=128 wait_served=1687 mark=8 end=3 late=18" \
  $B/udp250-analysis.txt
check "250: late count" "late=18" $B/udp250-analysis.txt
check "250: max delay" "max delay = 270 us" $B/udp250-analysis.txt
check "250: app metrics" \
  "presents=1687 ok=1669 late=18 contention=0 other=0 underrun=0 max_delay=270 served=11809" \
  $B/udp250-app.log
check "250: logsummary" "logsummary total=3513" $B/udp250-pc.log
check "250: logsummary no drop" "dropped=0" $B/udp250-pc.log

# 異常系：生成したフレーム列の DATA 1フレームを破損して UDP 送信
$B/pc_send $B/udp-corrupt-frames.bin --targets 250 > /dev/null 2>&1
$B/app_run --port 6130 --rate 0.14 --idle-ms 8000 > $B/udp-corrupt-app.log 2>&1 &
pid=$!
sleep 1
python3 - "$B/udp-corrupt-frames.bin" 6130 <<'PYEOF'
import os, socket, struct, sys
data = open(sys.argv[1], 'rb').read()
frames, i = [], 0
while i < len(data):
    ln = struct.unpack_from('<H', data, i + 3)[0] + 7
    frames.append(bytearray(data[i:i + ln])); i += ln
assert frames[1][2] == 0x16           # 2番目＝最初のDATAを破損
frames[1][10] ^= 0xFF
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
mine = '/tmp/muse-udpio-corrupt.sock'
try: os.unlink(mine)
except OSError: pass
s.bind(mine)
dest = '/tmp/muse-udpio-%s.sock' % sys.argv[2]
for f in frames:
    try:
        s.sendto(bytes(f), dest)
    except OSError:
        break  # 装置側が拒否して終了した後の送信は届かなくてよい
s.close()
os.unlink(mine)
PYEOF
wait $pid; app_rc=$?
if [ $app_rc -ne 0 ] && grep -q "rejected" $B/udp-corrupt-app.log; then
    echo "PASS: corrupt DATA over UDP rejected (app_rc=$app_rc)"
else
    echo "FAIL: corrupt DATA over UDP (app_rc=$app_rc)"; fail=1
fi

echo "run_udp_test: $([ $fail -eq 0 ] && echo ALL PASS || echo FAILURES)"
exit $fail
