/*
 * test_bus_master.c -- bus_master_ra8p のスレッド構成のホスト単体試験
 *
 * 確認すること（2026-12-05 のスレッド化：読取＝ブロッキングワーカー、
 * 照合＝キューの消費者、報告＝消費者が兼ねる）：
 *   1. 入力が無い間、読取スレッドはブロックして回らない
 *      （ボード層の読み呼出し 0 回、待ち呼出しはタイムアウト周期の
 *      回数だけ）。低優先度の生存スレッドが進み続けることも見る。
 *      ※ホストは多核のため単核の飢え自体は再現しない。ここで見るのは
 *      ループ形状（ブロックしているか）であり、実機の生存確認
 *      （ping／MON）は実機側の確認項目として残る。
 *   2. メッセージを流すと、キュー経由で照合まで届き、報告に
 *      msgs／words／reply rx・lost が正しく出る。
 *   3. 読取の有効／無効（bus_mock_receiver_set_enabled）が効く。
 *
 * ビルド（リポジトリ直下で）:
 *   gcc -I. -Ifw-ra8p-receiver -Ifw-ra8p-receiver/host -pthread \
 *       fw-ra8p-receiver/recv_core.c fw-ra8p-receiver/bus_master_ra8p.c \
 *       fw-ra8p-receiver/host/freertos_shim.c \
 *       fw-ra8p-receiver/host/board_host.c \
 *       fw-ra8p-receiver/host/test_bus_master.c -o test_bus_master
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "FreeRTOS.h"
#include "task.h"
#include "busmock_params.h"
#include "board_ra8p.h"
#include "board_host.h"

/* bus_master_ra8p.c の公開関数とスレッドエントリ */
void bus_mock_receiver_init(void);
void bus_mock_receiver_net_up(void);
void bus_mock_receiver_set_enabled(bool enabled);
uint32_t bus_mock_receiver_msg_drops(void);
void bus_reader_thread_entry(void * pv);
void hc_thread_entry(void * pv);
void report_thread_entry(void * pv);

static int s_failures = 0;
static int s_checks   = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        s_checks++;                                                     \
        if (!(cond)) {                                                  \
            s_failures++;                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                               \
    } while (0)

/* 生存スレッド（最低優先度。10 ms ごとに数える） */
static volatile uint32_t s_liveness = 0u;

static void liveness_thread(void * pv)
{
    (void) pv;
    for (;;)
    {
        s_liveness++;
        vTaskDelay(pdMS_TO_TICKS(10u));
    }
}

/* メッセージ生成は test_recv_core.c と同じ案A形式 */
static void make_msg(uint16_t msg[BUSMOCK_MSG_WORDS], uint8_t kind,
                     uint16_t seq, uint32_t ctr)
{
    msg[0] = (uint16_t) (((uint16_t) kind << 12) | (seq & 0x0FFFu));
    msg[1] = (uint16_t) (ctr & 0xFFFFu);
    msg[2] = (uint16_t) ((ctr >> 16) & 0xFFFFu);
    msg[3] = (uint16_t) ((ctr + 1u) & 0xFFFFu);
    msg[4] = (uint16_t) ((ctr + 2u) & 0xFFFFu);
    msg[5] = (uint16_t) ((ctr + 3u) & 0xFFFFu);
    msg[6] = (uint16_t) ((ctr + 4u) & 0xFFFFu);
}

/* 条件が満たされるまで待つ（10 ms 刻み、timeout_ms まで）。満たされれば 1 */
static int wait_until(int (*cond)(void *), void * arg, int timeout_ms)
{
    int t;
    for (t = 0; t < timeout_ms; t += 10)
    {
        if (cond(arg))
        {
            return 1;
        }
        usleep(10000);
    }
    return cond(arg);
}

static int capture_is(void * arg)
{
    return board_capture_count() >= (uint32_t) (long) arg;
}

static int report_has_msgs4(void * arg)
{
    (void) arg;
    return (host_udp_count() > 0u) &&
           (strstr(host_udp_last(), "msgs=4") != NULL);
}

int main(void)
{
    uint16_t msg[BUSMOCK_MSG_WORDS];
    int i;

    bus_mock_receiver_init();
    (void) xTaskCreate(bus_reader_thread_entry, "reader", 2048u, NULL, 5u, NULL);
    (void) xTaskCreate(hc_thread_entry, "hc", 2048u, NULL, 6u, NULL);
    (void) xTaskCreate(report_thread_entry, "report", 4096u, NULL, 3u, NULL);
    (void) xTaskCreate(liveness_thread, "live", 1024u, NULL, 1u, NULL);

    /* 1. 無入力：読取はブロックし、生存スレッドは進む */
    usleep(350000);
    printf("idle: liveness=%lu wait_calls=%lu read_calls=%lu\n",
           (unsigned long) s_liveness, (unsigned long) host_wait_calls(),
           (unsigned long) host_read_calls());
    CHECK(s_liveness >= 25u);
    CHECK(host_read_calls() == 0u);
    CHECK(host_wait_calls() <= 8u);
    CHECK(board_capture_count() == 0u);

    /* 2. 4件流す：キュー経由で照合まで届き、報告に反映される */
    bus_mock_receiver_net_up();
    for (i = 0; i < 4; i++)
    {
        make_msg(msg, 0xC, (uint16_t) i, (uint32_t) (100 + i));
        host_push_msg(msg);
    }
    CHECK(wait_until(capture_is, (void *) 4L, 2000));
    CHECK(bus_mock_receiver_msg_drops() == 0u);
    CHECK(wait_until(report_has_msgs4, NULL, 3000));
    if (host_udp_count() > 0u)
    {
        printf("report: %s", host_udp_last());
        CHECK(strstr(host_udp_last(), "words=28") != NULL);
        CHECK(strstr(host_udp_last(), "reply rx=4 lost=0") != NULL);
    }

    /* 3. 無効化すると取り込まず、有効化すると再開する */
    bus_mock_receiver_set_enabled(false);
    make_msg(msg, 0xC, 4u, 104u);
    host_push_msg(msg);
    usleep(300000);
    CHECK(board_capture_count() == 4u);
    bus_mock_receiver_set_enabled(true);
    CHECK(wait_until(capture_is, (void *) 5L, 2000));

    printf("test_bus_master: %d checks, %d failures\n", s_checks, s_failures);
    return (s_failures == 0) ? 0 : 1;
}
