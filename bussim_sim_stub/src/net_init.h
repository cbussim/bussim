/*
 * net_init.h -- ネットワーク初期化（正式 FSP 構成への統合、2026-11-15）
 *
 * 役割：FreeRTOS+TCP の初期化（静的 IP）を起動経路から呼べる
 * 形にしたプロジェクト側コード。生成物ではなくユーザーコード
 * （hal_entry.c と同じ位置づけ）。
 *
 * 設定の正本：
 *  - 静的 IP 192.168.1.200 / 255.255.255.0、GW・DNS 192.168.1.254
 *    … ether サンプル（ap_ra8d_0a_ether_sample）の net_thread_entry
 *      と送信側資産 fw-ra8d-sender/bus_board_ra8d.c の実績値
 *  - MAC … 生成物 g_ether0_mac_address（ra_gen/common_data.c）。
 *    サンプルでは hal_entry 側が I2C EEPROM から読み込んで上書き
 *    していたが、本プロジェクトには EEPROM 読みコードが無い
 *    （残課題。configuration-notes.md §6 参照）
 *  - IP タスク優先度・スタック、バッファ数 … 生成物
 *    ra_cfg/FreeRTOSIPConfig.h（サンプルの実生成値）
 */
#ifndef NET_INIT_H
#define NET_INIT_H

#ifdef __cplusplus
extern "C" {
#endif

/* FreeRTOS+TCP を初期化する。成功 0、失敗は負値。
 * 失敗時は IP タスクが生成されておらず、通常動作へ進んでは
 * いけない（P-3 と同じ規律：呼出し側が停止を明示する） */
int net_init(void);

/* 直近の net_init の結果（0 = 未実施または成功、負 = 失敗）。
 * デバッガから読める識別用の状態 */
int net_init_status(void);

#ifdef __cplusplus
}
#endif

#endif /* NET_INIT_H */
