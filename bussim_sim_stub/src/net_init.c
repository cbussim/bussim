/*
 * net_init.c -- ネットワーク初期化（正式 FSP 構成への統合、2026-11-15）
 *
 * FreeRTOS+TCP（IPv4 単一インターフェース互換経路）の
 * 初期化と、スタックが要求するアプリケーション側フックを提供
 * する。媒体は FSP 純正の rm_freertos_plus_tcp ネットワーク
 * インターフェース（r_ether 経由）であり、ここには媒体の
 * 代替実装は含まない。
 *
 * 初期化の失敗は戻り値で識別できる形にし、呼出し側（起動
 * スレッド）が通常動作へ進まないようにする（P-3 の規律）。
 */
#include "net_init.h"

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"

#include <string.h>

/* 生成物（ra_gen/common_data.c）：MAC アドレスの置き場。
 * サンプルでは EEPROM から読み込んで上書きしていた。本プロ
 * ジェクトには EEPROM 読みが無いため、現状は生成時の値が
 * そのまま使われる（残課題として configuration-notes.md
 * §6 に明記） */
extern uint8_t g_ether0_mac_address[6];

/* ether サンプル／送信側資産の実績値（静的割当て） */
static const uint8_t s_ip_address[4]   = { 192, 168, 1, 200 };
static const uint8_t s_net_mask[4]     = { 255, 255, 255, 0 };
static const uint8_t s_gateway[4]      = { 192, 168, 1, 254 };
static const uint8_t s_dns_server[4]   = { 192, 168, 1, 254 };

static volatile int s_net_init_status;   /* 0=未実施/成功、負=失敗 */

int net_init_status(void)
{
    return s_net_init_status;
}

int net_init(void)
{
    BaseType_t rc = FreeRTOS_IPInit(s_ip_address, s_net_mask, s_gateway,
                                    s_dns_server, g_ether0_mac_address);
    if (rc != pdPASS)
    {
        s_net_init_status = -1;
        return -1;
    }
    s_net_init_status = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* FreeRTOS+TCP が要求するアプリケーション側フック
 * （FreeRTOS_IP.h の宣言。乱数・シーケンス番号の生成器であり、
 *  媒体やプロトコルの代替実装ではない）                         */
/* ------------------------------------------------------------------ */

static uint32_t s_rand_state;

static uint32_t net_rand_next(void)
{
    if (s_rand_state == 0U)
    {
        /* 初期シード：MAC とティックの混合（再現性は要求されない） */
        uint32_t seed = (uint32_t) xTaskGetTickCount();
        for (int i = 0; i < 6; i++)
        {
            seed = (seed << 5) ^ (seed >> 3) ^ g_ether0_mac_address[i];
        }
        s_rand_state = seed | 1U;
    }
    /* LCG（Numerical Recipes の定数） */
    s_rand_state = (s_rand_state * 1664525U) + 1013904223U;
    return s_rand_state;
}

BaseType_t xApplicationGetRandomNumber(uint32_t * pulNumber)
{
    if (pulNumber == NULL)
    {
        return pdFAIL;
    }
    *pulNumber = net_rand_next();
    return pdPASS;
}

/* e2 studio 正式ビルド（FSP 同梱 FreeRTOS+TCP）向け互換追加。
 * 同梱スタック向けの生成 FreeRTOSIPConfig.h は
 * ipconfigRAND32() を ulRand() と定義する（ベンダサンプルの
 * 実生成物 ra_cfg/aws/FreeRTOSIPConfig.h で確認）。r11 の
 * V4.2.2 向け構成では ipconfigRAND32 自体が廃止されている
 * ため不要だが、同梱スタックでは ulRand() の実体が無いと
 * リンクエラーになる。生成器は net_rand_next() を共用する
 * だけの追加であり、V4.2.2 側では未使用のまま無害。
 * （BusSim-E2-Build-Kit-2026-11-16 で追加。それ以外の差分なし） */
uint32_t ulRand(void)
{
    return net_rand_next();
}

/* Ping 応答の通知フック（ipconfigSUPPORT_OUTGOING_PINGS=1 の
 * 生成設定が要求する。本装置は Ping を送信しないため、応答が
 * 来た場合の記録だけを行うアプリケーションフック） */
static volatile uint32_t s_ping_reply_count;

void vApplicationPingReplyHook(ePingReplyStatus_t eStatus, uint16_t usIdentifier)
{
    (void) eStatus;
    (void) usIdentifier;
    s_ping_reply_count++;
}

uint32_t ulApplicationGetNextSequenceNumber(uint32_t ulSourceAddress,
                                            uint16_t usSourcePort,
                                            uint32_t ulDestinationAddress,
                                            uint16_t usDestinationPort)
{
    (void) ulSourceAddress;
    (void) usSourcePort;
    (void) ulDestinationAddress;
    (void) usDestinationPort;
    return net_rand_next();
}
