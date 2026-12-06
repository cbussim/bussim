#!/bin/sh
# 段階5：UDP 異常注入試験（AF_UNIX 代替経路。実 UDP では
# udp_relay.py --family inet で同じ試験ができる）
#  欠落：装置は確定せず、何も実行しない（安全停止）
#  重複：順序検証で拒否する
#  入替：順序検証で拒否する
set -u
cd "$(dirname "$0")"
B=build
mkdir -p $B
CC="cc -std=c99 -Wall -Wextra -O1 -I. -I../fw-engine"
$CC -DUDP_IO_UNIX -o $B/pc_send pc_send.c seq_sender.c seq_codec.c \
    seqgen.c udp_io.c || exit 1
$CC -DUDP_IO_UNIX -o $B/app_run ra8d_app/app_run.c ra8d_app/ra8d_sim_app.c \
    seq_run.c table_builder.c seq_codec.c udp_io.c \
    ../fw-engine/engine.c ../fw-engine/backend_host.c || exit 1
APP_PORT=6311
RELAY_PORT=6310

start_stack() { # mode args...
    mode=$1; shift
    $B/app_run --port $APP_PORT --rate 0.14 --idle-ms 5000 \
        > $B/fault-$mode-app.log 2>&1 &
    APP_PID=$!
    python3 udp_relay.py --family unix --listen $RELAY_PORT \
        --target $APP_PORT --seconds 40 "$@" \
        > $B/fault-$mode-relay.log 2>&1 &
    RELAY_PID=$!
    sleep 1
}
stop_stack() {
    kill $RELAY_PID 2>/dev/null; wait $RELAY_PID 2>/dev/null
}

fail=0

# 対照：素通し（250機、基準どおり完了すること）
start_stack clean
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-clean-execlog.bin \
    > $B/fault-clean-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $pc_rc -eq 0 ] && [ $app_rc -eq 0 ] && \
   grep -q "presents=1687 ok=1669 late=18" $B/fault-clean-app.log; then
    echo "PASS: relay clean (250 targets complete)"
else
    echo "FAIL: relay clean pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# 欠落：DATA フレーム（#3）を落とす → 次フレームの開始位置
# 不一致で即座に順序エラー拒否され、何も実行されない。
# （送信側は、相手の終了を送信失敗または回収タイムアウト
# として観測する。どちらでも実行はされない）
start_stack drop --drop 3
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-drop-execlog.bin \
    > $B/fault-drop-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -ne 0 ] && grep -q "rejected: tb_result=5" $B/fault-drop-app.log \
   && ! grep -q "START accepted" $B/fault-drop-app.log; then
    echo "PASS: drop -> order error at next frame, nothing executed"
else
    echo "FAIL: drop pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# 重複：DATA フレーム（#3）を二重化 → 順序検証で拒否
start_stack dup --dup 3
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-dup-execlog.bin \
    > $B/fault-dup-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -ne 0 ] && grep -q "rejected" $B/fault-dup-app.log; then
    echo "PASS: duplicate -> rejected by order validation"
else
    echo "FAIL: dup pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# 入替：DATA フレーム #3/#4 を入れ替える → 順序検証で拒否
start_stack swap --swap 3
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-swap-execlog.bin \
    > $B/fault-swap-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -ne 0 ] && grep -q "rejected" $B/fault-swap-app.log; then
    echo "PASS: reorder -> rejected by order validation"
else
    echo "FAIL: swap pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# フレーム番号の特定（最終DATAとEND）
$B/pc_send $B/fault-frames.bin --targets 250 > /dev/null 2>&1
eval $(python3 - $B/fault-frames.bin <<'PYEOF'
import struct, sys
data = open(sys.argv[1], 'rb').read()
i, n, last_data, end = 0, 0, 0, 0
while i < len(data):
    ln = struct.unpack_from('<H', data, i + 3)[0] + 7
    n += 1
    if data[i + 2] == 0x16 and data[i + 5] == 0x02: last_data = n
    if data[i + 2] == 0x16 and data[i + 5] == 0x04: end = n
    i += ln
print(f"LAST_DATA={last_data} END_NO={end} TOTAL={n}")
PYEOF
)
echo "frames: total=$TOTAL last_data=$LAST_DATA end=$END_NO"

# 最終DATA欠落：END の総数照合で拒否される
start_stack drop-last --drop $LAST_DATA
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-droplast-execlog.bin \
    > $B/fault-droplast-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -ne 0 ] && grep -q "rejected: tb_result=7" $B/fault-drop-last-app.log; then
    echo "PASS: last DATA drop -> rejected at END count check"
else
    echo "FAIL: drop-last pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# END欠落：START が未確定のまま届き、拒否される
start_stack drop-end --drop $END_NO
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-dropend-execlog.bin \
    > $B/fault-dropend-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -ne 0 ] && grep -q "rejected" $B/fault-drop-end-app.log \
   && ! grep -q "START accepted" $B/fault-drop-end-app.log; then
    echo "PASS: END drop -> START rejected, nothing executed"
else
    echo "FAIL: drop-end pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

# 受信途中のタイムアウト：BEGIN＋DATA 2件だけ送って止める
$B/app_run --port $APP_PORT --rate 0.14 --idle-ms 4000 \
    > $B/fault-timeout-app.log 2>&1 &
APP_PID=$!
sleep 1
python3 - $B/fault-frames.bin $APP_PORT <<'PYEOF'
import os, socket, struct, sys
data = open(sys.argv[1], 'rb').read()
frames, i = [], 0
while i < len(data) and len(frames) < 3:
    ln = struct.unpack_from('<H', data, i + 3)[0] + 7
    frames.append(data[i:i + ln]); i += ln
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
mine = '/tmp/muse-udpio-partial.sock'
try: os.unlink(mine)
except OSError: pass
s.bind(mine)
for f in frames:
    s.sendto(f, '/tmp/muse-udpio-%s.sock' % sys.argv[2])
s.close(); os.unlink(mine)
PYEOF
wait $APP_PID; app_rc=$?
if [ $app_rc -ne 0 ] && grep -q "idle timeout" $B/fault-timeout-app.log \
   && ! grep -q "committed" $B/fault-timeout-app.log; then
    echo "PASS: mid-transfer timeout -> nothing committed or executed"
else
    echo "FAIL: timeout app_rc=$app_rc"; fail=1
fi

# EXECLOG欠落：装置は完了するが、PC側は欠落を検出して失敗を返す
start_stack drop-back --drop-back 1
$B/pc_send --udp 127.0.0.1:$RELAY_PORT --reply-port 6410 \
    --targets 250 --execlog-out $B/fault-dropback-execlog.bin \
    > $B/fault-dropback-pc.log 2>&1; pc_rc=$?
wait $APP_PID; app_rc=$?
stop_stack
if [ $app_rc -eq 0 ] && [ $pc_rc -ne 0 ] \
   && grep -q "INCOMPLETE" $B/fault-dropback-pc.log; then
    echo "PASS: EXECLOG chunk loss -> run completes, collection reports INCOMPLETE"
else
    echo "FAIL: drop-back pc_rc=$pc_rc app_rc=$app_rc"; fail=1
fi

echo "run_udp_fault_test: $([ $fail -eq 0 ] && echo ALL PASS || echo FAILURES)"
exit $fail
