# stage5_read_e_rev4.gdb -- PHY レジスタ直接読み取り（MDIO 経路の切り分け）
#
# 実行位置：段階4の失敗ループ（hal_entry.c:146）で停止した状態で実行する。
# R_ETHER_PHY_Read を GDB から呼び、PHY のレジスタを直接読む。
#
# 読み取り対象と期待値（LAN8740A、Microchip DS00001987A）：
#   reg 2  PHY識別1        期待値 0x0007（§4.2.3）
#   reg 3  PHY識別2        期待値 0xC131（§4.2.4）
#   reg 0  BMCR
#   reg 1  BMSR            2回連続で読む。リンクビット（bit 2）は
#                          Latch Low のため、判定は2回目の値で行う
#   reg 4  ANAR
#   reg 5  ANLPAR
#   reg 31 特殊制御/状態
#   reg 2  PHY識別1        最後に再読し、初回と一致するか確認する
# 各読み取りでは、関数の戻り値と読み取り値の両方を出力する。
#
# 格納先と復元：
#   読み取り値の格納先に s_boot_result を借りる。開始時に元の値
#   （-11のはず）を GDB の変数 $saved_result へ保存し、終了時に戻す。
#   スクリプトが途中で止まった場合も、$saved_result は GDB 側に残る。
#   その場合は次の1コマンドで復元できる：
#       set s_boot_result = $saved_result
#
# 競合対策：
#   呼び出し中は PRIMASK を 1 にして割り込みを止め、リンク監視タスク
#   による PIR（MDIO）操作と重ならないようにする。開始時に元の
#   PRIMASK を $saved_primask へ保存し、終了時に戻す。
#   スクリプトが途中で止まった場合の復元コマンド：
#       set $primask = $saved_primask
#   ターゲットは停止したままで、復元はユーザーの操作でのみ行われる。
#   MDIO の読み取りは読み取り専用で、繰り返しても状態は変わらない。
#
# 照合済みシンボル（対象 ELF：bussim_sim-28bab1fa.elf）：
#   R_ETHER_PHY_Read  0x02001291
#   g_ether_phy0_ctrl 0x22063B48
#   s_boot_result     0x2200017C（int、4バイト）
set pagination off
# 関数呼び出し中に信号が入った場合、呼び出しを取り消して元の状態へ戻す
set unwindonsignal on
echo === STAGE5 READ E rev4 (PHY registers via MDIO) ===\n
echo --- save state ---\n
set $saved_primask = $primask
set $saved_result = s_boot_result
print $saved_primask
print $saved_result
set $primask = 1
echo --- PHY ID 1 (reg 2): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 2, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- PHY ID 2 (reg 3): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 3, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMCR (reg 0): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 0, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMSR (reg 1) 1st read (may be latched): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 1, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- BMSR (reg 1) 2nd read (judge by this): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 1, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- ANAR (reg 4): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 4, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- ANLPAR (reg 5): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 5, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- Special Control/Status (reg 31): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 31, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- PHY ID 1 (reg 2) re-read (consistency): return value, then data ---\n
print R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 2, (uint32_t *) &s_boot_result)
print/x s_boot_result
echo --- restore state ---\n
set s_boot_result = $saved_result
set $primask = $saved_primask
print s_boot_result
print $primask
echo === STAGE5 READ E rev4 END ===\n
