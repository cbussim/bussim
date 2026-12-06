/*
 * ra8d_udp_shim.c — 実機側 UDP 媒体（FreeRTOS+TCP）
 *
 * ra8d_ether_glue.c が要求する媒体依存の3関数を提供する。
 * スタックは ether サンプルの構成（FreeRTOS+TCP、
 * FreeRTOS_IPInit はサンプル由来の net スレッド側の責務）
 * を土台とし、Ping デモを本シムの UDP 送受信へ置き換える
 * 位置づけ（ether-sample-config-analysis.md §確定事項）。
 *
 * 境界：
 *  ・IP 初期化（静的IP 192.168.1.200、MAC は EEPROM 由来）は
 *    プロジェクト側（net_init）が行う。本シムは
 *    ra8d_udp_shim_start() で受信タスクを起こし、その結果
 *    （LISTENING 到達か FAILED か）を有界待ちで起動側へ返す。
 *  ・ネットワーク起動状態は ra8d_udp_shim_status() で起動側
 *    から読み出せる（ra8d_udp_shim.h）。受信タスク内の
 *    ソケット生成・bind の失敗は FAILED＋失敗箇所＋戻り値
 *    として残り、起動成功と誤認されることはない。
 *  ・送信先は「セッション送信元へだけ」：SEQ BEGIN の
 *    送信元だけを送信先として保持する。他の送信元の
 *    フレームでは送信先を動かさない（EXECLOG の誤送信防止）。
 *  ・glue_last_peer_token は直近の受信フレームの送信元。
 *    アプリ核がセッション固定の照合に使う。
 *  ・UDP ポートは旧ファームの実績値 5000 を仮置きする。
 *    現行プロトコルでの確定値ではない（統合パラメータ）。
 *
 * 状態：ソース実装済み。正式 FSP 構成への統合（r8）で
 * ターゲットイメージへの実リンクを確認済み。起動状態管理
 * （r9）はホスト側の失敗注入試験で確認済み。実機動作は
 * 未実施。
 */
#ifdef RA8D_FSP_GLUE

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"

#include "../seqwire.h"
#include "../../fw-ra8d-backend/backend_ra8d.h"
#include "ra8d_udp_shim.h"
#include "ra8d_ether_glue.h"
#include <string.h>
#include <stdio.h>

#ifndef SHIM_UDP_PORT
#define SHIM_UDP_PORT        5000u
#endif
/* 起動側の有界待ち（ミリ秒）。実装上の選択値であり、プロト
 * コルや仕様の値ではない。ネットワーク確立（リンクアップ＋
 * IP タスクの初期化完了）に対して十分な余裕を持たせた値 */
#ifndef SHIM_START_WAIT_MS
#define SHIM_START_WAIT_MS   10000u
#endif
#define SHIM_FRAME_MAX       (SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD)
#define SHIM_RX_STACK_WORDS  512u
#define SHIM_RX_PRIORITY     2u

static Socket_t  s_sock = FREERTOS_INVALID_SOCKET;
static struct freertos_sockaddr s_dest;       /* セッション送信元 */
static int       s_dest_valid;
static uint32_t  s_last_token;
/* 受信フレームバッファ。FreeRTOS_recvfrom が CPU コピーで
 * 書き込むだけで DMA には渡らないため、DTCM（.dtcm_bss、
 * BSP 起動時にゼロ初期化）に置く（r10） */
static uint8_t   s_rx_buf[SHIM_FRAME_MAX] __attribute__((section(".dtcm_bss")));

/* ネットワーク起動状態（P-3 の規律：起動側から読み出して
 * 識別できる静的状態。書込みは受信タスクのみ、読み出しは
 * ra8d_udp_shim_status 経由） */
static volatile int      s_net_state  = SHIM_NET_NOT_STARTED;
static volatile int      s_fail_step  = SHIM_NET_FAIL_NONE;
static volatile int32_t  s_fail_value = 0;
static volatile uint32_t s_wait_ticks = 0;

/* ---- ベンチ診断（2026-12-04、ベンチコピーのみ。リポジトリには入れない）：
 * 受信タスクの状態と受信件数を 1 秒ごとに 192.168.1.100:50011 へ
 * テキストで送る。実機で UDP 応答が無い原因の切り分け用 */
static volatile uint32_t s_diag_rx_count = 0;
static volatile uint8_t  s_diag_last_type = 0;
static volatile uint8_t  s_diag_last_sub  = 0;
static volatile uint32_t s_diag_rx_loop   = 0;   /* 受信タスクの周回数 */

static void shim_diag_task(void * pv)
{
    (void) pv;
    static char line[160];
    Socket_t ds = FREERTOS_INVALID_SOCKET;
    struct freertos_sockaddr to;
    memset(&to, 0, sizeof(to));
    to.sin_family = FREERTOS_AF_INET4;
    to.sin_port = FreeRTOS_htons(50011u);
    to.sin_address.ulIP_IPv4 = FreeRTOS_inet_addr_quick(192, 168, 1, 100);
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (ds == FREERTOS_INVALID_SOCKET)
        {
            ds = FreeRTOS_socket(FREERTOS_AF_INET4, FREERTOS_SOCK_DGRAM,
                                 FREERTOS_IPPROTO_UDP);
            if (ds == FREERTOS_INVALID_SOCKET) continue;
        }
        uint32_t tk;
        int sess = glue_session_peer(&tk) ? 1 : 0;
        int n = snprintf(line, sizeof(line),
            "[DSTAT] state=%d fail=%d fv=%ld wait=%lu rx=%lu loop=%lu last=%02X/%02X dest=%d sess=%d netup=%d\r\n",
            (int) s_net_state, (int) s_fail_step, (long) s_fail_value,
            (unsigned long) s_wait_ticks,
            (unsigned long) s_diag_rx_count,
            (unsigned long) s_diag_rx_loop,
            (unsigned) s_diag_last_type, (unsigned) s_diag_last_sub,
            (int) s_dest_valid, sess,
            (int) (FreeRTOS_IsNetworkUp() != pdFALSE));
        if (n > 0)
            (void) FreeRTOS_sendto(ds, line, (size_t) n, 0, &to, sizeof(to));
    }
}

void ra8d_udp_shim_status(ra8d_udp_shim_status_t * out)
{
    if (out == NULL) return;
    out->state      = s_net_state;
    out->fail_step  = s_fail_step;
    out->fail_value = s_fail_value;
    out->wait_ticks = s_wait_ticks;
}

static uint32_t peer_token(const struct freertos_sockaddr * a)
{
    return (uint32_t) a->sin_address.ulIP_IPv4 ^
           ((uint32_t) FreeRTOS_ntohs(a->sin_port) << 16);
}

uint32_t glue_last_peer_token(void)
{
    return s_last_token;
}

uint64_t glue_now_counts(void)
{
    return backend_ra8d_now_counts();
}

int glue_udp_send(const uint8_t * frame, uint32_t len)
{
    if (s_sock == FREERTOS_INVALID_SOCKET || !s_dest_valid) return -1;
    int32_t n = FreeRTOS_sendto(s_sock, frame, len, 0, &s_dest,
                                sizeof(s_dest));
    return (n == (int32_t) len) ? 0 : -1;
}

static void shim_rx_task(void * pv)
{
    (void) pv;
    /* ネットワークの立ち上がりを待ってからソケットを作る。
     * 待ち自体は無期限だが、状態（WAITING）と経過ティックを
     * 公開し続けるため、未接続のまま待っている状態は異常と
     * 区別して起動側・デバッガから観測できる */
    TickType_t wait0 = xTaskGetTickCount();
    s_net_state = SHIM_NET_WAITING;
    while (FreeRTOS_IsNetworkUp() == pdFALSE) {
        s_diag_rx_loop++;
        s_wait_ticks = (uint32_t) (xTaskGetTickCount() - wait0);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    s_wait_ticks = (uint32_t) (xTaskGetTickCount() - wait0);

    s_sock = FreeRTOS_socket(FREERTOS_AF_INET4, FREERTOS_SOCK_DGRAM,
                             FREERTOS_IPPROTO_UDP);
    if (s_sock == FREERTOS_INVALID_SOCKET) {
        /* 失敗を残してから終了する。起動成功とは誤認されない */
        s_fail_step  = SHIM_NET_FAIL_SOCKET;
        s_fail_value = -1;  /* 無効ソケット値 ((Socket_t)~0U) */
        s_net_state  = SHIM_NET_FAILED;
        vTaskDelete(NULL); return;
    }
    struct freertos_sockaddr bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = FREERTOS_AF_INET4;
    bind_addr.sin_port = FreeRTOS_htons(SHIM_UDP_PORT);
    bind_addr.sin_address.ulIP_IPv4 = 0u;   /* 全インターフェース */
    BaseType_t brc = FreeRTOS_bind(s_sock, &bind_addr, sizeof(bind_addr));
    if (brc != 0) {
        s_fail_step  = SHIM_NET_FAIL_BIND;
        s_fail_value = (int32_t) brc;   /* +TCP の戻り値をそのまま保持 */
        s_net_state  = SHIM_NET_FAILED;
        vTaskDelete(NULL); return;
    }
    TickType_t rcv_to = pdMS_TO_TICKS(20);
    (void) FreeRTOS_setsockopt(s_sock, 0, FREERTOS_SO_RCVTIMEO,
                               &rcv_to, sizeof(rcv_to));

    /* ここに到達して初めて「UDP ポートが待ち受けている」と
     * 言える。起動側はこの状態を見て起動完了と判断する */
    s_net_state = SHIM_NET_LISTENING;
    glue_init();
    for (;;) {
        s_diag_rx_loop++;
        struct freertos_sockaddr from;
        socklen_t from_len = sizeof(from);
        int32_t n = FreeRTOS_recvfrom(s_sock, s_rx_buf, sizeof(s_rx_buf),
                                      0, &from, &from_len);
        if (n > 0) {
            s_diag_rx_count++;
            if (n >= 3) s_diag_last_type = s_rx_buf[2];
            if (n >= 6) s_diag_last_sub  = s_rx_buf[5];
            s_last_token = peer_token(&from);
            /* 送信先はセッション送信元だけに固定する (A-4):
             * BEGIN であっても、セッションが確立している間に
             * 他の送信元から届いたものでは送信先を動かさない。
             * BEGIN 以外のフレームでは設定しない */
            if (n >= 6 && s_rx_buf[2] == SEQ_TYPE_SEQ &&
                s_rx_buf[5] == SEQ_SUB_BEGIN) {
                uint32_t sess_token;
                if (!glue_session_peer(&sess_token) ||
                    sess_token == s_last_token) {
                    s_dest = from;
                    s_dest_valid = 1;
                }
            }
            glue_rx_frame(s_rx_buf, (uint32_t) n);
        }
        glue_poll();
    }
}

int ra8d_udp_shim_start(void)
{
    (void) xTaskCreate(shim_diag_task, "dstat", 1024, NULL, 1, NULL);
    if (xTaskCreate(shim_rx_task, "udp_rx", SHIM_RX_STACK_WORDS, NULL,
                    SHIM_RX_PRIORITY, NULL) != pdPASS)
        return SHIM_START_ERR_TASK;

    /* 受信タスクの結果確定（LISTENING／FAILED）まで有界時間
     * だけ待つ。タスク生成の成功だけでは 0 を返さない。
     * 時間切れの場合、受信タスクは WAITING のまま残り、
     * 状態は ra8d_udp_shim_status() で観測できる */
    TickType_t t0 = xTaskGetTickCount();
    for (;;) {
        if (s_net_state == SHIM_NET_LISTENING) return SHIM_START_OK;
        if (s_net_state == SHIM_NET_FAILED)   return SHIM_START_ERR_FAILED;
        if ((TickType_t) (xTaskGetTickCount() - t0) >=
            pdMS_TO_TICKS(SHIM_START_WAIT_MS))
            return SHIM_START_ERR_TIMEOUT;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#endif /* RA8D_FSP_GLUE */
