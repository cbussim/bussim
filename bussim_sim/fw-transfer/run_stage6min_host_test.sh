#!/bin/sh
# stage6-min ホスト往復試験（ボードなし）
#  工程6最小シーケンス（PRESENT → IRQ_SET → END、WAIT_SERVED を含まない
#  3イベント）のフレーム列を、生成器 stage6_min_gen.c の実コードで生成し、
#  ホスト版アプリ（ra8d_app）へ送り、装置側ログの期待文字列と、送信側が
#  実際に受信した EXECLOG 応答の復元結果の両方をゴールデン値と照合する。
#  輸送は run_samplemin_host_test.sh と同じ AF_UNIX データグラム代替
#  （この環境では実 UDP の sendto が制限されるため）。
#  期待値の出典：生成器の出力（table_crc32 / data_crc32）と、本スクリプト
#  初回実行時のホスト実測（2026-11-24）。実機の期待値ではない。
set -u
cd "$(dirname "$0")"
B=build/stage6min
mkdir -p $B
CC="cc -std=c99 -Wall -Wextra -O1 -DUDP_IO_UNIX -I. -I../fw-engine"
$CC -o $B/app_run ra8d_app/app_run.c ra8d_app/ra8d_sim_app.c \
    seq_run.c table_builder.c seq_codec.c udp_io.c \
    ../fw-engine/engine.c ../fw-engine/backend_host.c || exit 1

# フレーム列は生成器の実コードで作る（手書きの黄金列は使わない）
GEN="cc -std=c99 -Wall -Wextra -O1 -I. -I../fw-engine"
$GEN -o $B/stage6_min_gen ../docs/design/examples/stage6_min_gen.c \
    seq_codec.c || exit 1
( cd $B && ./stage6_min_gen > gen.log 2>&1 ) || exit 1
FRAMES=$B/stage6-min-pc-to-device.bin
[ -f "$FRAMES" ] || { echo "FAIL: frames not found: $FRAMES"; exit 1; }

fail=0
check() { # name pattern file
    if grep -q "$2" "$3"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi
}
check "generator table_crc32 = 0xdc43df50" "table_crc32 = 0xdc43df50" $B/gen.log
check "generator data_crc32 = 0xe498a978"  "data_crc32 = 0xe498a978"  $B/gen.log
check "generator stream 275 bytes / 5 frames" \
  "pc-to-device stream: 275 bytes, 5 frames" $B/gen.log

PORT=6151
$B/app_run --port $PORT --rate 0.14 --idle-ms 8000 > $B/app.log 2>&1 &
pid=$!
sleep 1
python3 - "$FRAMES" $PORT > $B/rx.log 2>&1 <<'PYEOF'
import os, socket, struct, sys, time

def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 \
                else (crc << 1) & 0xFFFF
    return crc

data = open(sys.argv[1], 'rb').read()
frames, i = [], 0
while i < len(data):
    ln = struct.unpack_from('<H', data, i + 3)[0] + 7
    frames.append(data[i:i + ln]); i += ln

s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
mine = '/tmp/muse-udpio-stage6min-reply.sock'
try: os.unlink(mine)
except OSError: pass
s.bind(mine)
dest = '/tmp/muse-udpio-%s.sock' % sys.argv[2]
for f in frames:
    try:
        s.sendto(bytes(f), dest)
    except OSError:
        break  # 装置側終了後の送信は届かなくてよい
    time.sleep(0.05)

# --- EXECLOG 応答の受信と復元 ---
records = []
terminated = False
crc_ok = True
s.settimeout(1.0)
deadline = time.time() + 8.0
while time.time() < deadline and not terminated:
    try:
        d = s.recv(65535)
    except socket.timeout:
        continue
    except OSError:
        break
    if len(d) < 7 or d[0] != 0xAA or d[1] != 0x55:
        continue
    typ = d[2]
    ln = struct.unpack_from('<H', d, 3)[0]
    if len(d) < ln + 7:
        continue
    body = d[2:5 + ln]
    got_crc = struct.unpack_from('<H', d, 5 + ln)[0]
    if crc16(body) != got_crc:
        crc_ok = False
        continue
    if typ != 0x36:
        continue
    payload = d[5:5 + ln]
    off, cnt = struct.unpack_from('<IH', payload, 0)
    for k in range(cnt):
        r = payload[6 + k * 40: 6 + (k + 1) * 40]
        ev_id, = struct.unpack_from('<I', r, 0)
        seq_id, action, result, prov = r[4], r[5], r[6], r[7]
        sched, execu, delay = struct.unpack_from('<QQq', r, 8)
        records.append((ev_id, seq_id, action, result, delay))
    if cnt == 0:
        terminated = True
s.close()
try: os.unlink(mine)
except OSError: pass

def check(name, ok):
    print(('PASS: ' if ok else 'FAIL: ') + name)

check('rx: EXECLOG terminator received', terminated)
check('rx: all EXECLOG frames CRC16 ok', crc_ok)
check('rx: record count == 3', len(records) == 3)
check('rx: ev_id sequence == 1,2,3',
      [r[0] for r in records] == [1, 2, 3])
check('rx: actions == PRESENT(1),IRQ_SET(2),END(9)',
      [r[2] for r in records] == [1, 2, 9])
check('rx: all results ok (0)', all(r[3] == 0 for r in records))
for r in records:
    print('rx record: ev=%d seq=%d action=%d result=%d delay=%d'
          % (r[0], r[1], r[2], r[3], r[4]))
PYEOF
wait $pid

check "table committed (events=3 words=7)" "table committed (events=3 words=7)" $B/app.log
check "START accepted (CRC verified)"     "START accepted (CRC verified)"     $B/app.log
check "execution metrics" \
  "validate_err=0 done=1 end_t=60 presents=1 ok=1 late=0 contention=0 other=0 underrun=0" $B/app.log
check "served words and log entries"      "served=7 log=3"                    $B/app.log
check "execlog sent (3 entries)"          "execlog sent (3 entries)"          $B/app.log
for t in "rx: EXECLOG terminator received" "rx: all EXECLOG frames CRC16 ok" \
         "rx: record count == 3" "rx: ev_id sequence == 1,2,3" \
         "rx: actions == PRESENT(1),IRQ_SET(2),END(9)" \
         "rx: all results ok (0)"; do
    check "$t" "PASS: $t" $B/rx.log
done
cat $B/rx.log | grep "^rx record" || true

echo "run_stage6min_host_test: $([ $fail -eq 0 ] && echo ALL PASS || echo FAILURES)"
exit $fail
