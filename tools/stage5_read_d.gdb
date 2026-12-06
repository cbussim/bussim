# stage5_read_d.gdb rev3 -- 工程5：段階4タイムアウトの分岐判別読み取り
# 実行位置：起動失敗状態（hal_entry の失敗ループ等）で CPU を停止させたあと。
# 対象 ELF：bussim_sim-28bab1fa.elf（アドレスはこの ELF で照合済み。
# ファームウェアを作り直した場合は、アドレスの再照合が必要）
#
# 構成：アドレス直読みを先に実行し、型付き表示を後に置く。型付き表示で
# GDB エラーが出ても、判別に必要な値（直読み分）は取得済みになる。
#
# 判別の要点（この読み取りは絞り込みであり、断定ではない）：
#   previous_link_status はドライバが保持する状態である。DOWN (0) は
#   「ドライバがリンク成立を一度も記録していない」ことを示すが、
#   PHY の BMSR が一度も立たなかったことの証明にはならない。
#   必要になった場合だけ、PHY レジスタの直接確認を別途行う。
#   分岐1：previous_link_status = DOWN (0)
#          → リンク成立が記録されていない（物理／MDIO 側を優先して調べる）
#   分岐2：previous_link_status = UP (1) かつ link_change = LINK_UP (2)
#          かつ link_establish_status = DOWN (0)
#          → 自動交渉の完了か相手能力の解決で停止（do_link 再試行中）
#
# アドレス対応（ELF 28bab1fa で照合済み）：
#   g_ether0_ctrl = 0x22063B20：previous_link_status は +24 (0x22063B38)、
#   link_change は +28 (0x22063B3C)、link_establish_status は +36 (0x22063B44)
#   g_ether_phy0_ctrl = 0x22063B48：interface_status は +16 (0x22063B58)
#   xCheckLinkStatusTaskHandle = 0x22064D70、xRxHanderTaskHandle = 0x22064D74
set pagination off
echo === STAGE5 READ D rev3 (link diagnosis) ===\n
echo --- raw reads first (branch decision values) ---\n
print *(unsigned int *)0x22063B38
print *(unsigned int *)0x22063B3C
print *(unsigned int *)0x22063B44
print *(unsigned int *)0x22063B58
print *(void **)0x22064D70
print *(void **)0x22064D74
echo --- typed prints (reference) ---\n
print g_ether0_ctrl.previous_link_status
print g_ether0_ctrl.link_change
print g_ether0_ctrl.link_establish_status
print g_ether_phy0_ctrl.interface_status
print 'NetworkInterface.c'::xCheckLinkStatusTaskHandle
print 'NetworkInterface.c'::xRxHanderTaskHandle
echo === STAGE5 READ D rev3 END ===\n
