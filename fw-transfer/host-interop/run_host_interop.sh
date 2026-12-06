#!/bin/sh
# PCスタブ対向 (ホスト結合) のビルドと実行。
#   ケース1: stage6-min (最小往復、EXECLOG 3件)
#   ケース2: pc-stub-check (AUTO_SEQ と同じ表、提示4通・28語、
#            スタブの照合まで突き合わせる)
# 輸送は AF_UNIX データグラム (UDP_IO_UNIX。この VM では実 UDP の
# sendto が塞がれているための代替で、コード経路は同一)。
set -u
cd "$(dirname "$0")"
ROOT=../..
B=build
mkdir -p $B
CC="cc -std=c99 -Wall -Wextra -O1 -pthread"
INC="-I. -I.. -I$ROOT/fw-engine -I$ROOT/fw-ra8d-backend -I$ROOT/fw-ra8d-backend/test/mock -I$ROOT/bussim_sim/src -I$ROOT/bussim_sim/fw-ra8p-receiver"

echo "== build =="
$CC -I.. -I$ROOT/fw-engine -o $B/stub_check_gen stub_check_gen.c \
    ../seq_codec.c || exit 1
$CC -I$ROOT/docs/design/examples -I.. -I$ROOT/fw-engine \
    -o $B/stage6_min_gen $ROOT/docs/design/examples/stage6_min_gen.c \
    ../seq_codec.c || exit 1
$CC -DUDP_IO_UNIX $INC -o $B/stub_check_send stub_check_send.c \
    ../udp_io.c ../seq_codec.c || exit 1
$CC -DUDP_IO_UNIX $INC -o $B/host_stub_run host_stub_run.c \
    ../ra8d_app/ra8d_sim_app.c ../table_builder.c ../seq_codec.c \
    ../udp_io.c $ROOT/fw-engine/engine.c \
    $ROOT/fw-ra8d-backend/backend_ra8d.c \
    $ROOT/fw-ra8d-backend/test/mock_fsp.c \
    host_notify_instance.c host_rtos_shim.c \
    $ROOT/bussim_sim/src/rx_stub.c \
    $ROOT/bussim_sim/fw-ra8p-receiver/recv_core.c || exit 1
echo "build OK"

(cd $B && ./stub_check_gen > gen.log 2>&1) || { cat $B/gen.log; exit 1; }
(cd $B && ./stage6_min_gen > stage6min-gen.log 2>&1) || { cat $B/stage6min-gen.log; exit 1; }

fail=0
check() { # name pattern file
    if grep -q "$2" "$3"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi
}

run_case() { # tag bin port replyport
    rm -f "/tmp/muse-udpio-$3.sock" "/tmp/muse-udpio-$4.sock"
    timeout 40 $B/host_stub_run --port "$3" > "$B/$1-dev.log" 2>&1 &
    devpid=$!
    sleep 1
    $B/stub_check_send "$B/$2" --udp "127.0.0.1:$3" --reply-port "$4" \
        --execlog-out "$B/$1-execlog.bin" > "$B/$1-send.log" 2>&1
    sendrc=$?
    wait $devpid; devrc=$?
    echo "-- $1: send rc=$sendrc, device rc=$devrc"
    cat "$B/$1-send.log"
    cat "$B/$1-dev.log"
    if [ $sendrc -ne 0 ]; then echo "FAIL: $1 sender"; fail=1; fi
    if [ $devrc -ne 0 ]; then echo "FAIL: $1 device"; fail=1; fi
}

echo "== case 1: stage6-min =="
run_case stage6min stage6-min-pc-to-device.bin 5110 5210
check "stage6min execlog complete" "execlog: 3 records, completed=True" $B/stage6min-send.log
check "stage6min stub took 7 words" "stub taken=7" $B/stage6min-dev.log
check "stage6min stub verified 1 msg" "total_msgs=1" $B/stage6min-dev.log

echo "== case 2: pc-stub-check =="
run_case pcstub pc-stub-check-pc-to-device.bin 5112 5212
check "pcstub execlog complete" "execlog: 9 records, completed=True" $B/pcstub-send.log
check "pcstub backend completed 4" "presents_completed=4" $B/pcstub-dev.log
check "pcstub backend served 28" "words_served=28" $B/pcstub-dev.log
check "pcstub stub took 28 words" "stub taken=28" $B/pcstub-dev.log
check "pcstub stub verified 4 msgs" "total_msgs=4" $B/pcstub-dev.log
check "pcstub reply kind x2" "kind 0xC received=2 lost=0" $B/pcstub-dev.log
check "pcstub sweep kind x2" "kind 0x8 received=2 lost=0" $B/pcstub-dev.log

if [ $fail -eq 0 ]; then echo "run_host_interop: ALL PASS"; else echo "run_host_interop: FAILURES"; fi
exit $fail
