#!/bin/sh
# BusSim 完全自動化 結合試験（ホスト側・ボードなし）
#  1コマンドで次を全部実行し、統合レポートを残す。
#    - 全ホストスイート（tools/run_all_host_tests.sh、17スイート）
#    - sample-min 往復試験（fw-transfer/run_samplemin_host_test.sh）
#  レポート: tools/reports/full-integration-<日時>.log
#  終了コード: 全 PASS なら 0、それ以外は 1。
#  判定は各節の終了コードを保持した変数で行う（レポート文字列の検索には
#  依存しない）。
#  何度実行しても同じ手順・同じ判定になる（再現性）。
#  実機（RA8D）側の試験は対象外。実機側は工程5読み取りスクリプトと
#  工程6スクリプト（設計済み・実装は承認後）で別に自動化する。
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
STAMP=$(date +%Y%m%d-%H%M%S)
RDIR="$ROOT/tools/reports"
mkdir -p "$RDIR"
REPORT="$RDIR/full-integration-$STAMP.log"

fail=0
{
echo "BusSim full integration (host, boardless)"
echo "date: $(date '+%Y-%m-%d %H:%M:%S %Z')"
echo "git HEAD: $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
dirty=$(git status --porcelain 2>/dev/null | wc -l)
if [ "$dirty" -gt 0 ]; then
    echo "working tree: UNCOMMITTED CHANGES PRESENT ($dirty entries)"
    git status --porcelain 2>/dev/null | head -20
else
    echo "working tree: clean"
fi
echo ""
} > "$REPORT"

echo "== host suites (run_all_host_tests.sh) ==" >> "$REPORT"
if bash tools/run_all_host_tests.sh >> "$REPORT" 2>&1; then
    echo "SECTION PASS: host suites" >> "$REPORT"
else
    echo "SECTION FAIL: host suites" >> "$REPORT"; fail=1
fi
echo "" >> "$REPORT"

echo "== sample-min round trip (run_samplemin_host_test.sh) ==" >> "$REPORT"
if bash fw-transfer/run_samplemin_host_test.sh >> "$REPORT" 2>&1; then
    echo "SECTION PASS: sample-min" >> "$REPORT"
else
    echo "SECTION FAIL: sample-min" >> "$REPORT"; fail=1
fi
echo "" >> "$REPORT"

if [ $fail -eq 0 ]; then
    echo "OVERALL: ALL PASS" >> "$REPORT"
else
    echo "OVERALL: FAILURES" >> "$REPORT"
fi
cat "$REPORT"
exit $fail
