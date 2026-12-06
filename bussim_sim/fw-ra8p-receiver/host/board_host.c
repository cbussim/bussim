/*
 * board_host.c -- ホスト試験用ボード層（board_ra8p.h の実装）
 *
 * 提示側の語列は試験が host_push_word で入れる FIFO。
 * board_wait_data_ready は条件変数でブロックする（実機の
 * MODE 2 のタスク通知に相当する待ち方）。呼出し回数を数え、
 * 読取スレッドが回っていないことを試験から確認できるようにする。
 */
#include "board_ra8p.h"
#include "board_host.h"

#include <pthread.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* 語 FIFO                                                             */
/* ------------------------------------------------------------------ */

#define HOST_FIFO_WORDS (8192u)

static pthread_mutex_t s_mu   = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cond = PTHREAD_COND_INITIALIZER;
static uint16_t s_fifo[HOST_FIFO_WORDS];
static uint32_t s_head  = 0u;
static uint32_t s_count = 0u;

static uint32_t s_wait_calls = 0u;
static uint32_t s_read_calls = 0u;

void host_push_word(uint16_t word)
{
    pthread_mutex_lock(&s_mu);
    if (s_count < HOST_FIFO_WORDS)
    {
        s_fifo[(s_head + s_count) % HOST_FIFO_WORDS] = word;
        s_count++;
        pthread_cond_signal(&s_cond);
    }
    pthread_mutex_unlock(&s_mu);
}

void host_push_msg(const uint16_t msg[BUSMOCK_MSG_WORDS])
{
    uint32_t i;
    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        host_push_word(msg[i]);
    }
}

uint32_t host_wait_calls(void)
{
    return s_wait_calls;
}

uint32_t host_read_calls(void)
{
    return s_read_calls;
}

/* ------------------------------------------------------------------ */
/* board_ra8p.h の実装                                                 */
/* ------------------------------------------------------------------ */

void board_init(void)
{
    pthread_mutex_lock(&s_mu);
    s_head = 0u;
    s_count = 0u;
    s_wait_calls = 0u;
    s_read_calls = 0u;
    pthread_mutex_unlock(&s_mu);
}

void board_set_read_addr(uint32_t word_addr)
{
    (void) word_addr;
}

static uint32_t s_pace_cycles = 0u;

void board_set_pace_cycles(uint32_t cycles)
{
    s_pace_cycles = cycles;
}

uint32_t board_get_pace_cycles(void)
{
    return s_pace_cycles;
}

bool board_data_ready(void)
{
    bool ready;
    pthread_mutex_lock(&s_mu);
    ready = (s_count > 0u);
    pthread_mutex_unlock(&s_mu);
    return ready;
}

void board_set_reader_task(void * task_handle)
{
    (void) task_handle; /* ホストの待ちは条件変数。通知先は不要 */
}

bool board_wait_data_ready(uint32_t timeout_ms)
{
    struct timespec ts;
    bool ready;

    pthread_mutex_lock(&s_mu);
    s_wait_calls++;
    if (s_count == 0u)
    {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += (time_t) (timeout_ms / 1000u);
        ts.tv_nsec += (long) (timeout_ms % 1000u) * 1000000L;
        if (ts.tv_nsec >= 1000000000L)
        {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        while (s_count == 0u)
        {
            if (pthread_cond_timedwait(&s_cond, &s_mu, &ts) != 0)
            {
                break;
            }
        }
    }
    ready = (s_count > 0u);
    pthread_mutex_unlock(&s_mu);
    return ready;
}

uint16_t board_bus_read_word(void)
{
    uint16_t w = 0u;
    pthread_mutex_lock(&s_mu);
    s_read_calls++;
    if (s_count > 0u)
    {
        w = s_fifo[s_head];
        s_head = (s_head + 1u) % HOST_FIFO_WORDS;
        s_count--;
    }
    pthread_mutex_unlock(&s_mu);
    return w;
}

void board_data_clear(void)
{
    /* ホストでは FLAG は無い（P-24 の実クリアはボード層の TODO） */
}

uint32_t board_sector_count(void)
{
    return 0u;
}

uint32_t board_reply_irq_count(void)
{
    return 0u;
}

/* ------------------------------------------------------------------ */
/* サイクル計測（CPU 1 GHz 前提：1 サイクル＝1 ns）                     */
/* ------------------------------------------------------------------ */

uint32_t board_cycle_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t) ((uint64_t) ts.tv_sec * 1000000000u + (uint64_t) ts.tv_nsec);
}

uint32_t board_us_to_cycles(uint32_t us)
{
    return us * 1000u;
}

uint32_t board_cycles_to_us(uint32_t cycles)
{
    return cycles / 1000u;
}

bool board_hc_transact(uint32_t timeout_cycles, uint32_t * elapsed_cycles)
{
    (void) timeout_cycles;
    if (elapsed_cycles != NULL)
    {
        *elapsed_cycles = board_us_to_cycles(42u); /* 模擬応答 42 µs */
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* UDP 報告の捕捉                                                      */
/* ------------------------------------------------------------------ */

static char     s_udp_buf[1024];
static uint32_t s_udp_count = 0u;

bool board_udp_open(void)
{
    return true;
}

bool board_udp_send(const void * data, uint32_t len)
{
    pthread_mutex_lock(&s_mu);
    if (len >= sizeof s_udp_buf)
    {
        len = (uint32_t) sizeof s_udp_buf - 1u;
    }
    memcpy(s_udp_buf, data, len);
    s_udp_buf[len] = '\0';
    s_udp_count++;
    pthread_mutex_unlock(&s_mu);
    return true;
}

uint32_t host_udp_count(void)
{
    return s_udp_count;
}

const char * host_udp_last(void)
{
    return s_udp_buf;
}

/* ------------------------------------------------------------------ */
/* キャプチャリング                                                    */
/* ------------------------------------------------------------------ */

#define HOST_CAPTURE_DEPTH (128u)

static uint16_t s_capture[HOST_CAPTURE_DEPTH][BUSMOCK_MSG_WORDS];
static uint32_t s_capture_count = 0u;

void board_capture_push(const uint16_t msg[BUSMOCK_MSG_WORDS])
{
    pthread_mutex_lock(&s_mu);
    memcpy(s_capture[s_capture_count % HOST_CAPTURE_DEPTH], msg,
           sizeof s_capture[0]);
    s_capture_count++;
    pthread_mutex_unlock(&s_mu);
}

uint32_t board_capture_count(void)
{
    return s_capture_count;
}

bool board_capture_peek(uint32_t back, uint16_t msg_out[BUSMOCK_MSG_WORDS])
{
    bool ok = false;
    pthread_mutex_lock(&s_mu);
    if (back < s_capture_count)
    {
        uint32_t idx = (s_capture_count - 1u - back) % HOST_CAPTURE_DEPTH;
        memcpy(msg_out, s_capture[idx], sizeof s_capture[0]);
        ok = true;
    }
    pthread_mutex_unlock(&s_mu);
    return ok;
}
