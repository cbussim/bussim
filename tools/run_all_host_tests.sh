#!/bin/sh
# run_all_host_tests.sh -- BusSim ホスト試験の一括実行ランナー
#
# 使い方:
#   sh tools/run_all_host_tests.sh
#
# 動作:
#   - 各ホストスイートを /tmp の一時ディレクトリへ新規ビルドして実行する
#     (作業ツリーにはビルド成果物を残さない。何度でも再実行できる)
#   - スイートごとの PASS/FAIL と件数を標準出力に集計し、最後に総合行を出す
#   - 終了コード: 全スイート合格なら 0、1件でも失敗があれば 1
#   - ビルド/実行ログは一時ディレクトリ内に残し、パスを最後に表示する
#
# 例外:
#   - fw-transfer/run_udp_test.sh、run_udp_fault_test.sh、
#     run_stage6min_host_test.sh は各スクリプト自身の流儀で
#     fw-transfer/build/ を使う (従来どおり)
#   - C# 側の試験 (pc-app-csharp) は対象外。Windows 側で別途実施する
#   - fw-comm-test はホスト実行できるテスト本体がリポジトリ内に無いため、
#     ハード非依存コア (comm_test_core.c) のコンパイル確認のみ行い、
#     合否の集計には含めない (BUILD-OK として別表示)
#
# 基準値 (2026-11-20 監査で再実行・一致を確認した値):
#   engine 77 / sim-core 10 / txn 52 / transfer 22 / validator 17 /
#   flood 13 / backend 61 / writepath 11 / init-failure 5 / stop-race 6 /
#   glue 41 / network-startup 38 (6 cases) / log-analyze 4 /
#   large-scan 標準ケース: ok 3030, late 7, max_delay 264 us, served 21259, log 6213
#   provider-template: テンプレート方式の全イベント機械一致（提示 6,072 件）
#   stage6min 14 (工程6最小シーケンスの往復。CRC は DC43DF50 / E498A978)
#   app-session は基準値なし (ALL PASS が合格条件)

set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(mktemp -d /tmp/bussim-host-tests.XXXXXX)
BIN="$WORK/bin"
LOGS="$WORK/logs"
mkdir -p "$BIN" "$LOGS"

CC=${CC:-gcc}
CFLAGS="-std=c99 -Wall -Wextra -Werror"
RUN_TIMEOUT=${RUN_TIMEOUT:-300}

START=$(date +%s)
PASSN=0
FAILN=0
LINES=""

note() { # name verdict detail
    if [ "$2" = "PASS" ]; then
        PASSN=$((PASSN + 1))
    elif [ "$2" = "FAIL" ]; then
        FAILN=$((FAILN + 1))
    fi
    LINES="$LINES
$1|$2|$3"
    printf '%-16s %-4s %s\n' "$1" "$2" "$3"
}

extract_count() { # name logfile -> 件数表示の文字列
    case "$1" in
        engine)
            grep -oE 'pass=[0-9]+ fail=[0-9]+' "$2" | tail -1 ;;
        sim-core)
            grep -oE '[0-9]+ cases passed, [0-9]+ cases failed' "$2" | tail -1 ;;
        large-scan)
            line=$(grep '^case A-standard:' "$2" | tail -1)
            if [ -n "$line" ]; then
                ok=$(echo "$line" | grep -oE 'ok=[0-9]+' | head -1)
                late=$(echo "$line" | grep -oE 'late=[0-9]+' | head -1)
                delay=$(echo "$line" | grep -oE 'max_delay=[0-9]+' | head -1)
                served=$(echo "$line" | grep -oE 'served=[0-9]+' | head -1)
                logn=$(echo "$line" | grep -oE 'log=[0-9]+' | head -1)
                echo "standard900: $ok $late $delay $served $logn"
            else
                echo "(standard case line not found)"
            fi ;;
        network-startup)
            total=$(grep -oE '\([0-9]+ checks' "$2" | grep -oE '[0-9]+' | awk '{s += $1} END {print s + 0}')
            cases=$(grep -oE '[0-9]+ cases, [0-9]+ failed' "$2" | tail -1)
            echo "$total checks, $cases" ;;
        app-session)
            n=$(grep -c 'PASS' "$2")
            verdict=$(tail -1 "$2")
            echo "$n PASS lines / $verdict" ;;
        udp-coupling|udp-fault)
            n=$(grep -c '^PASS:' "$2")
            verdict=$(tail -1 "$2")
            echo "$n PASS lines / $verdict" ;;
        transfer|validator|log-analyze)
            grep -oE '[0-9]+ passed, [0-9]+ failed' "$2" | tail -1 ;;
        *)
            grep -oE '[0-9]+ checks, [0-9]+ failed' "$2" | tail -1 ;;
    esac
}

run_and_note() { # name, then command...
    name=$1; shift
    timeout "$RUN_TIMEOUT" "$@" >"$LOGS/$name.log" 2>&1
    rc=$?
    cnt=$(extract_count "$name" "$LOGS/$name.log")
    if [ $rc -eq 0 ]; then
        note "$name" PASS "$cnt"
    else
        note "$name" FAIL "$cnt (exit=$rc, log: $LOGS/$name.log)"
    fi
}

build_fail() { # name
    note "$1" FAIL "build failed (log: $LOGS/$1.build.log)"
}

echo "BusSim host test runner"
echo "repo: $ROOT"
echo "work: $WORK"
echo "----------------------------------------------------------------"

# --- fw-engine -------------------------------------------------------------
S=engine
if ( cd "$ROOT/fw-engine" && $CC $CFLAGS -I. engine.c backend_host.c test_engine.c -o "$BIN/test_engine" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_engine"
else build_fail $S; fi

S=sim-core
if ( cd "$ROOT/fw-engine" && $CC $CFLAGS -I. engine.c backend_host.c test_sim_core.c -o "$BIN/test_sim_core" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_sim_core"
else build_fail $S; fi

S=large-scan
if ( cd "$ROOT/fw-engine" && $CC $CFLAGS -I. engine.c backend_host.c test_scan_large.c -o "$BIN/test_scan_large" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_scan_large"
else build_fail $S; fi

S=provider-template
if ( cd "$ROOT/fw-engine" && $CC $CFLAGS -I. -I../fw-transfer engine.c provider_template.c ../fw-transfer/seqgen.c ../fw-transfer/seqgen_template.c test_provider_template.c -o "$BIN/test_provider_template" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_provider_template"
else build_fail $S; fi

S=log-tier3
if ( cd "$ROOT/fw-engine" && $CC $CFLAGS -I. engine.c test_log_tier3_engine.c -o "$BIN/test_log_tier3_engine" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_log_tier3_engine"
else build_fail $S; fi

S=template-compose
if ( cd "$ROOT/fw-transfer" && $CC $CFLAGS -I../fw-engine -I. -Ira8d_app ../fw-engine/engine.c ../fw-engine/provider_template.c seqgen.c seqgen_template.c seq_codec.c seq_sender.c table_builder.c ra8d_app/template_compose.c ra8d_app/test_template_compose.c -o "$BIN/test_template_compose" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_template_compose"
else build_fail $S; fi

S=recv-core
if ( cd "$ROOT" && $CC $CFLAGS -I. -Ifw-ra8p-receiver fw-ra8p-receiver/recv_core.c fw-ra8p-receiver/test_recv_core.c -o "$BIN/test_recv_core" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_recv_core"
else build_fail $S; fi

# --- fw-txn ----------------------------------------------------------------
# 試験ファイル自身の usleep 用に -D_DEFAULT_SOURCE が必要 (監査Aの注記)
S=txn
if ( cd "$ROOT/fw-txn" && $CC $CFLAGS -I. -D_DEFAULT_SOURCE bus_txn.c ../fw-engine/engine.c ../fw-engine/backend_host.c test_bus_txn.c -o "$BIN/test_bus_txn" -pthread ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_bus_txn"
else build_fail $S; fi

# --- fw-transfer (codec / validator / flood) -------------------------------
S=transfer
if ( cd "$ROOT/fw-transfer" && $CC -std=c99 -Wall -Wextra -O1 test_transfer.c seq_codec.c seqgen.c seq_sender.c table_builder.c seq_run.c ../fw-engine/engine.c ../fw-engine/backend_host.c -o "$BIN/test_transfer" -lm ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_transfer"
else build_fail $S; fi

S=validator
if ( cd "$ROOT/fw-transfer" && $CC $CFLAGS -I. -I../fw-engine test_validate.c seq_validate.c seqgen.c seq_codec.c -o "$BIN/test_validate" -lm ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_validate"
else build_fail $S; fi

S=flood
if ( cd "$ROOT/fw-transfer" && $CC $CFLAGS -I. -I../fw-engine test_seqgen_flood.c seqgen.c seq_codec.c -o "$BIN/test_flood" -lm ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_flood"
else build_fail $S; fi

# --- fw-ra8d-backend -------------------------------------------------------
# 文書化されたビルド行に -I. (backend_ra8d.h の検索) が必要 (監査Aの注記)
S=backend
if ( cd "$ROOT/fw-ra8d-backend" && $CC $CFLAGS -I test/mock -I. -I ../fw-engine ../fw-engine/engine.c backend_ra8d.c test/mock_fsp.c test/test_backend_ra8d.c -o "$BIN/test_backend" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_backend"
else build_fail $S; fi

S=writepath
if ( cd "$ROOT/fw-ra8d-backend" && $CC $CFLAGS -I test/mock -I test/rtos_shim -I. -I../fw-engine -I../fw-txn test/test_writepath_e2e.c sim_app.c backend_ra8d.c test/mock_fsp.c test/rtos_shim/freertos_shim.c ../fw-txn/bus_txn.c ../fw-engine/engine.c -lm -pthread -o "$BIN/test_writepath" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_writepath"
else build_fail $S; fi

S=init-failure
if ( cd "$ROOT/fw-ra8d-backend" && $CC $CFLAGS -I test/mock -I test/rtos_shim -I. -I../fw-engine -I../fw-txn test/test_init_failure.c sim_app.c backend_ra8d.c test/mock_fsp.c test/rtos_shim/freertos_shim.c ../fw-txn/bus_txn.c ../fw-engine/engine.c -lm -pthread -o "$BIN/test_initfail" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_initfail"
else build_fail $S; fi

S=stop-race
if ( cd "$ROOT/fw-ra8d-backend" && $CC $CFLAGS -I test/mock -I test/rtos_shim -I. -I../fw-engine -I../fw-txn test/test_stop_race.c sim_app.c backend_ra8d.c test/mock_fsp.c test/rtos_shim/freertos_shim.c ../fw-txn/bus_txn.c ../fw-engine/engine.c -lm -pthread -o "$BIN/test_stoprace" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_stoprace"
else build_fail $S; fi

# --- fw-transfer/ra8d_app (glue / app-session / network-startup) -----------
# GLUE_STAGING_TIMEOUT_US の短縮は P5 (C-2 自律失効) の試験時間のため。
# 製品既定値は 10 秒 (ra8d_ether_glue.c の定義)
S=glue
if ( cd "$ROOT/fw-transfer/ra8d_app" && $CC -std=c99 -Wall -Wextra -DRA8D_FSP_GLUE -DGLUE_STAGING_TIMEOUT_US=300000 -I. -I.. -I../../fw-engine -I../../fw-ra8d-backend -I../../fw-ra8d-backend/test/mock -I../../fw-ra8d-backend/test/rtos_shim test_glue_integration.c ra8d_ether_glue.c ra8d_sim_app.c template_compose.c ../seq_codec.c ../seqgen.c ../seqgen_template.c ../seq_sender.c ../table_builder.c ../seq_run.c ../../fw-ra8d-backend/sim_app.c ../../fw-ra8d-backend/backend_ra8d.c ../../fw-ra8d-backend/test/mock_fsp.c ../../fw-ra8d-backend/test/rtos_shim/freertos_shim.c ../../fw-txn/bus_txn.c ../../fw-engine/engine.c ../../fw-engine/provider_template.c ../../fw-engine/backend_host.c -lm -pthread -o "$BIN/test_glue" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_glue"
else build_fail $S; fi

S=app-session
if ( cd "$ROOT/fw-transfer/ra8d_app" && $CC -std=c99 -Wall -Wextra -I. -I.. -I../../fw-engine test_app_session.c ra8d_sim_app.c ../seq_codec.c ../seqgen.c ../seq_sender.c ../table_builder.c ../seq_run.c ../../fw-engine/engine.c ../../fw-engine/backend_host.c -o "$BIN/test_app_session" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_app_session"
else build_fail $S; fi

S=network-startup
if ( cd "$ROOT/fw-transfer/ra8d_app" && $CC -std=c99 -Wall -Wextra -Werror -DRA8D_FSP_GLUE -DSHIM_START_WAIT_MS=600 -I shim_host_stubs -I.. -I../../fw-engine test_shim_net_state.c ra8d_udp_shim.c -pthread -o "$BIN/test_shim_net" ) >"$LOGS/$S.build.log" 2>&1; then
    run_and_note $S "$BIN/test_shim_net"
else build_fail $S; fi

# --- fw-transfer shell suites ----------------------------------------------
run_and_note udp-coupling sh "$ROOT/fw-transfer/run_udp_test.sh"
run_and_note udp-fault sh "$ROOT/fw-transfer/run_udp_fault_test.sh"
run_and_note log-analyze sh "$ROOT/fw-transfer/test_log_analyze.sh"
run_and_note stage6min sh "$ROOT/fw-transfer/run_stage6min_host_test.sh"

# --- fw-comm-test (compile only; 集計には含めない) --------------------------
S=comm-test-core
if ( cd "$ROOT" && $CC $CFLAGS -I. -Ifw-comm-test -c fw-comm-test/comm_test_core.c -o "$BIN/comm_test_core.o" ) >"$LOGS/$S.build.log" 2>&1; then
    note $S BUILD-OK "compile only (no host test main in repo)"
else
    note $S FAIL "build failed (log: $LOGS/$S.build.log)"
fi

# --- summary ----------------------------------------------------------------
END=$(date +%s)
echo "----------------------------------------------------------------"
printf '%-16s %-4s %s\n' "SUITE" "RESULT" "DETAIL"
echo "$LINES" | while IFS='|' read -r n v d; do
    [ -n "$n" ] && printf '%-16s %-4s %s\n' "$n" "$v" "$d"
done
echo "----------------------------------------------------------------"
echo "logs: $LOGS"
echo "elapsed: $((END - START)) s"
if [ $FAILN -eq 0 ]; then
    echo "OVERALL: ALL PASS ($PASSN suites)"
    exit 0
else
    echo "OVERALL: FAILURES ($PASSN passed, $FAILN failed)"
    exit 1
fi
