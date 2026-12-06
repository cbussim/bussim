#!/bin/bash
# Build and run the claim-sample pair host test (spec section 17
# item 4). The sample sources are compiled unmodified; all FSP /
# FreeRTOS / TCP dependencies are the stubs in stubs/.
#
# Two binaries are built: test_pair (both boards on a 1 ms tick)
# and test_pair_drift (the slave TU built with a 999 us tick, so
# the two boards' clocks drift like independent crystals).
set -u
cd "$(dirname "$0")"
CC=${CC:-gcc}
CFLAGS="-std=c99 -Wall -Wextra -O1 -pthread"
INC="-I stubs -I ../master-claim/ra8p -I ../ra8d -I ../ra8p"
SRC_MASTER="../master-claim-r2/bus_reader_thread_entry.c ../master-claim/ra8p/sample_bus.c ../master-claim/ra8p/b3_report.c"
SRC_SLAVE="../master-claim/ra8d/sample_present.c"
SRC_STUB="hal_stub.c rtos_shim_vt.c sockets_stub.c test_claim_pair.c"
mkdir -p build

echo "== build test_pair (slave tick 1000 us) =="
$CC $CFLAGS $INC $SRC_SLAVE $SRC_MASTER $SRC_STUB -o build/test_pair || exit 1

echo "== build test_pair_drift (slave tick 999 us) =="
$CC $CFLAGS $INC -DHARNESS_TICK_US=999 -c $SRC_SLAVE -o build/sample_present_drift.o || exit 1
$CC $CFLAGS $INC -DHARNESS_SLAVE_TICK_US=999 -c test_claim_pair.c -o build/test_main_drift.o || exit 1
$CC $CFLAGS $INC -c ../master-claim-r2/bus_reader_thread_entry.c -o build/master_drift.o || exit 1
$CC $CFLAGS $INC -c ../master-claim/ra8p/sample_bus.c -o build/sample_bus_drift.o || exit 1
$CC $CFLAGS $INC -c ../master-claim/ra8p/b3_report.c -o build/b3_drift.o || exit 1
$CC $CFLAGS $INC -c hal_stub.c -o build/hal_stub_drift.o || exit 1
$CC $CFLAGS $INC -c rtos_shim_vt.c -o build/shim_drift.o || exit 1
$CC $CFLAGS $INC -c sockets_stub.c -o build/sockets_drift.o || exit 1
$CC $CFLAGS build/sample_present_drift.o build/test_main_drift.o build/master_drift.o \
    build/sample_bus_drift.o build/b3_drift.o build/hal_stub_drift.o build/shim_drift.o \
    build/sockets_drift.o -o build/test_pair_drift -pthread || exit 1

echo "== build OK =="
if [ "${1:-}" = "build-only" ]; then
    exit 0
fi

rc=0
for c in a1 a2 b; do
    echo "== run case $c (test_pair) =="
    ./build/test_pair "$c" || rc=1
done
echo "== run case a3 (test_pair_drift) =="
./build/test_pair_drift a3 || rc=1
echo "== overall: $([ $rc -eq 0 ] && echo PASS || echo FAIL) =="
exit $rc
