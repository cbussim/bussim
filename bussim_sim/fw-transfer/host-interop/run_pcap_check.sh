#!/bin/sh
# pcap 経由の投入 (キャプチャ → 取り出し → PCスタブ送信) の自己確認。
#   1. run_host_interop.sh でビルドとフレーム列の生成を行う
#   2. pc-stub-check のフレーム列を試験用 pcap に包む (frames_to_pcap.py)
#   3. pcap から取り出し (pcap_to_frames.py)、元のフレーム列と一致を確認
#   4. 取り出したフレーム列で対向を実行し、ケース2と同じ合格条件で判定
# Scapy が要る: PYTHON に scapy の入った python を渡す
#   例: PYTHON=/path/to/venv/bin/python sh run_pcap_check.sh
set -u
cd "$(dirname "$0")"
PY=${PYTHON:-python3}
B=build

sh run_host_interop.sh > $B/pcap-base.log 2>&1 || {
    echo "FAIL: base interop run"; tail -5 $B/pcap-base.log; exit 1; }

$PY frames_to_pcap.py $B/pc-stub-check-pc-to-device.bin $B/pcstub.pcap || exit 1
$PY pcap_to_frames.py $B/pcstub.pcap $B/pcstub-from-pcap.bin || exit 1
if cmp -s $B/pc-stub-check-pc-to-device.bin $B/pcstub-from-pcap.bin; then
    echo "PASS: pcap round trip is byte-identical"
else
    echo "FAIL: pcap round trip differs"; exit 1
fi

rm -f /tmp/muse-udpio-5114.sock /tmp/muse-udpio-5214.sock
timeout 40 $B/host_stub_run --port 5114 > $B/pcap-dev.log 2>&1 &
devpid=$!
sleep 1
$B/stub_check_send $B/pcstub-from-pcap.bin --udp 127.0.0.1:5114 \
    --reply-port 5214 --execlog-out $B/pcap-execlog.bin > $B/pcap-send.log 2>&1
sendrc=$?
wait $devpid; devrc=$?

fail=0
check() { if grep -q "$2" "$3"; then echo "PASS: $1"; else echo "FAIL: $1"; fail=1; fi; }
[ $sendrc -eq 0 ] || { echo "FAIL: sender rc=$sendrc"; fail=1; }
[ $devrc -eq 0 ] || { echo "FAIL: device rc=$devrc"; fail=1; }
check "pcap execlog complete" "execlog: 9 records, completed=True" $B/pcap-send.log
check "pcap backend served 28" "words_served=28" $B/pcap-dev.log
check "pcap stub verified 4 msgs" "total_msgs=4" $B/pcap-dev.log

if [ $fail -eq 0 ]; then echo "run_pcap_check: ALL PASS"; else echo "run_pcap_check: FAILURES"; fi
exit $fail
