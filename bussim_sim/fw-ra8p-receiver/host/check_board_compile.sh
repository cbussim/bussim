#!/bin/sh
# check_board_compile.sh -- board_ra8p.c のコンパイル確認（ホスト）
#
# FSP スタブ（host/fsp-stubs/）で board_ra8p.c を3構成でコンパイル
# だけ確認する。実機プロジェクトでしか現れない BUSSIM_IRQ_ENABLED=1
# の経路（MODE 1／MODE 2）を、ベンチへ持ち込む前に机上で潰す。
# 実行はしない（レジスタ実アドレスへ触るコードを含むため）。
# リポジトリ直下で実行する。
set -e
INC="-I. -Ifw-ra8p-receiver -Ifw-ra8p-receiver/host -Ifw-ra8p-receiver/host/fsp-stubs"
for cfg in "" "-DBUSSIM_IRQ_ENABLED=1 -DBUSMOCK_RX_READY_MODE=1" "-DBUSSIM_IRQ_ENABLED=1 -DBUSMOCK_RX_READY_MODE=2"; do
    echo "cfg: [$cfg]"
    gcc -std=c99 -Wall -Wextra -Werror -c $cfg $INC fw-ra8p-receiver/board_ra8p.c -o /tmp/board_ra8p_check.o
done
gcc -std=c99 -Wall -Wextra -Werror -c $INC fw-ra8p-receiver/bus_master_ra8p.c -o /tmp/bus_master_check.o
echo "board compile checks: OK"
