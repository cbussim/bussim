# stage5_read_f.gdb rev1 -- 段階4失敗時の PHY 診断の読み取り
# 実行位置：段階4の失敗ループで停止した状態。
# ファームウェア側で取得済みの診断値を、メモリ読み取りだけで取得する。
# （GDB の関数呼び出しは本デバッグ環境では使わない）
#
# 取得内容：
#   起動状態（段階と結果）
#   PHY レジスタの戻り値と値（対象と順序：2, 3, 0, 1（1回目）,
#     1（2回目）, 4, 5, 31, 2（再読）。識別の期待値は 0x0007／0xC131）
#   ETHERC0 の写し（順序：ECMR, ECSR, ECSIPR, PIR, PSR）
#   EDMAC の写し（順序：EESR, EDTRR, EDRRR）
#   ピン機能設定の写し（順序：P401 = ET0_MDC、P402 = ET0_MDIO、
#     P403 = ET0_LINKSTA）
#   設定 PHY アドレスと、アドレス 0〜31 の走査結果
#     （識別レジスタ 2 の値と戻り値）
set pagination off
echo === STAGE5 READ F rev1 (PHY diagnostic capture) ===\n
echo --- boot state ---\n
print s_boot_stage
print s_boot_result
echo --- PHY diag done flag (1 = captured) ---\n
print s_phy_diag_done
echo --- PHY register return codes (0 = FSP_SUCCESS) ---\n
print s_phy_diag_err
echo --- PHY register values {2, 3, 0, 1(1st), 1(2nd), 4, 5, 31, 2} ---\n
print/x s_phy_diag_val
echo --- ETHERC0 {ECMR, ECSR, ECSIPR, PIR, PSR} ---\n
print/x s_phy_diag_etherc
echo --- EDMAC {EESR, EDTRR, EDRRR} ---\n
print/x s_phy_diag_edmac
echo --- PFS {P401 MDC, P402 MDIO, P403 LINKSTA} ---\n
print/x s_phy_diag_pfs
echo --- configured PHY address ---\n
print s_phy_diag_cfg_addr
echo --- address scan return codes (address 0..31) ---\n
print s_phy_scan_err
echo --- address scan values, PHY ID 1 per address (0..31) ---\n
print/x s_phy_scan_val
echo === STAGE5 READ F rev1 END ===\n
