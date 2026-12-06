# stage5_read_e.gdb rev3 -- PHY レジスタ直接読み取り（MDIO 経路の切り分け）
# 実行位置：段階4の失敗ループ（hal_entry.c:146）等で停止した状態。
# R_ETHER_PHY_Read を GDB から呼び、PHY のレジスタを直接読む。
# 書き込み先には s_boot_result を借りる（値は記録済みのため上書き可）。
# 読み取り対象：2=PHY識別1、3=PHY識別2、0=BMCR、1=BMSR（2回読み）、
#               4=ANAR、5=ANLPAR、31=特殊制御/状態、最後に識別を再読（整合確認）
# 期待値：識別1 = 0x0007、識別2 = 0xC131
#   （LAN8740A、Microchip DS00001987A §4.2.3／§4.2.4）
# BMSR のリンクビット（bit 2）は Latch Low のため、1回目は過去の
# リンクダウンを保持している場合がある。判定は2回目の値で行う。
# 呼び出し中は PRIMASK で割り込みをマスクし、PIR 操作の競合を防ぐ。
set pagination off
echo === STAGE5 READ E rev3 (PHY registers via MDIO) ===\n
set $saved_primask = $primask
set $primask = 1
echo --- PHY ID 1 (reg 2) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 2, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- PHY ID 2 (reg 3) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 3, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMCR (reg 0) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 0, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMSR (reg 1) 1st read (may be latched) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 1, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMSR (reg 1) 2nd read (judge by this) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 1, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- ANAR (reg 4) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 4, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- ANLPAR (reg 5) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 5, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- Special Control/Status (reg 31) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 31, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- PHY ID 1 (reg 2) re-read (consistency) ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 2, (uint32_t *) &s_boot_result)
print/x s_boot_result
set $primask = $saved_primask
echo === STAGE5 READ E rev3 END ===\n
