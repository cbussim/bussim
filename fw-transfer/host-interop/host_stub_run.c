/*
 * host_stub_run.c -- PCスタブ対向 (ホスト結合) の装置側実行。
 *
 * app_run.c (工程5のホスト往復) との違いは、エンジンのバックエンドが
 * ホスト模擬 (backend_host) ではなく実物の RA8D バックエンド
 * (backend_ra8d.c、FSP はモック) であり、受信スタブ (rx_stub.c +
 * 検証コア recv_core) を有効化して提示を取り込ませる点である。
 * これにより「PCスタブ → BusSim → 受信スタブ」の流れを VM 上で
 * 通しで確認する (実機の媒体層は再現しない机上の確認)。
 *
 * バスの配線は wire スレッドが代行する:
 *   - バックエンドが PODR に出したデータ線の値を PIDR へ写す
 *     (スタブは PIDR をサンプルして取り込む)
 *   - FLAG (P509) の PODR の変化を PIDR へ写し、エッジで
 *     notify_irq_callback を呼ぶ (ICU の代行)
 *   - WR (PA10) は非活性 (High) のまま保持する (対抗側の書込みなし)
 *
 * 時刻: モックの論理タイマ (mock_gpt_counter) を実時間で進める
 * (1 カウント = 1 µs)。エンジンとバックエンドは実機と同じく
 * このカウンタを時刻として使う。
 *
 * 使い方: host_stub_run --port N [--idle-ms M]
 * 輸送は udp_io (UDP_IO_UNIX のとき AF_UNIX データグラム)。
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>

#include "../udp_io.h"
#include "../ra8d_app/ra8d_sim_app.h"
#include "../seq_codec.h"
#include "../table_builder.h"
#include "engine.h"
#include "backend_ra8d.h"
#include "hal_data.h"
#include "iodefine.h"
#include "rx_stub.h"

/* rx_stub.c の公開シンボル (rx_stub.h に宣言が無いもの) */
extern void notify_irq_callback(external_irq_callback_args_t * p_args);
extern volatile uint16_t g_rx_stub_words[32];
extern volatile uint32_t g_rx_stub_words_n;

/* ---------------- バス配線スレッド (配線と ICU の代行) ---------------- */

static volatile int g_wire_stop;

static void * wire_thread(void * pv)
{
    (void) pv;
    static external_irq_callback_args_t args;
    uint32_t prev_flag = (R_PORT5->PIDR >> 9) & 1u;
    unsigned spin = 0;

    /* 写しはポーリングではなく連続で行う。スタブの取り込みは
     * 1語ごとに即座に次語へ進むため、写しが遅れると PIDR が
     * 前の語のまま読まれる (実機ではピンの値がそのまま読める)。
     * 1024回に1回だけスケジューラへ譲る */
    while (!g_wire_stop)
    {
        /* データ線: PODR の出力値を PIDR へ写す */
        R_PORT6->PIDR = R_PORT6->PODR;
        R_PORT10->PIDR = (uint16_t) ((R_PORT10->PIDR & ~0x0101u) |
                                     (R_PORT10->PODR & 0x0101u));

        /* FLAG (P509): エッジで割込みコールバックを呼ぶ */
        uint32_t flag = (R_PORT5->PODR >> 9) & 1u;
        if (flag != prev_flag)
        {
            if (flag) R_PORT5->PIDR |= (uint16_t) (1u << 9);
            else      R_PORT5->PIDR &= (uint16_t) ~(1u << 9);
            prev_flag = flag;
            notify_irq_callback(&args);
        }
        if (++spin >= 1024u)
        {
            spin = 0;
            sched_yield();
        }
    }
    return NULL;
}

/* ---------------- EXECLOG 送出 ---------------- */

static udp_chan_t * g_emit_chan;
static int udp_emit(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void) ctx;
    return udp_send_frame(g_emit_chan, frame, len);
}

/* ---------------- 実行 (seq_runner_exec の RA8D バックエンド版) -------- */

static int run_with_ra8d_backend(tb_t * tb, const backend_t * be,
                                 engine_t ** eng_out)
{
    if (tb->state != TB_ST_COMMITTED) return -1;

    seq_desc_t descs[SEQ_MAX_SEQS];
    uint32_t ns = tb_seq_count(tb);
    const seq_desc_t * src = tb_descs(tb);
    for (uint32_t i = 0; i < ns; i++)
    {
        descs[i] = src[i];
        uint32_t cnt = 0;
        descs[i].events = tb_seq_events(tb, i, &cnt);
        descs[i].n_events = cnt;
    }
    region_desc_t regs[SEQ_MAX_REGIONS];
    uint32_t nr = tb_region_count(tb);
    for (uint32_t i = 0; i < nr; i++)
    {
        uint32_t loaded = 0;
        const uint16_t * words = tb_region_words(tb, i, &loaded);
        regs[i].id = tb_region_id(tb, i);
        regs[i].capacity_words = tb_region_capacity(tb, i);
        regs[i].loaded_words = loaded;
        regs[i].generation = tb_region_generation(tb, i);
        regs[i].owner_seq = -1;
        /* 装置側グルー (ra8d_ether_glue.c) と同じく、表の確定時に
         * 領域をバックエンドへ登録する。これが無いと提示のアーミングが
         * 成立せず、確定呼び出しが未ロードとして落ちる */
        if (NULL != words)
        {
            (void) backend_ra8d_region_define(regs[i].id, words,
                                               regs[i].capacity_words);
            (void) backend_ra8d_region_set_loaded(regs[i].id, loaded);
        }
    }

    engine_t * e = engine_create(be, descs, ns, NULL, 0, regs, nr);
    if (NULL == e) return -2;
    *eng_out = e;
    uint32_t verr = engine_validate(e);
    engine_set_timing(e, 200, 2000);
    if (!engine_start_check(e)) return -3;
    engine_start(e, 0);
    printf("host_stub_run: engine started (validate_err=%u)\n", verr);
    fflush(stdout);

    /* 論理タイマを実時間で進めながらエンジンを回す (上限 10 秒) */
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uint64_t advanced = 0;
    long guard = 0;
    while (!engine_all_done(e) && advanced < 10000000u && guard++ < 4000000L)
    {
        struct timespec tn;
        clock_gettime(CLOCK_MONOTONIC, &tn);
        uint64_t now_us = (uint64_t) (tn.tv_sec - t0.tv_sec) * 1000000u +
                          (uint64_t) (tn.tv_nsec - t0.tv_nsec) / 1000u;
        if (now_us > advanced)
        {
            mock_gpt_counter += (uint32_t) (now_us - advanced);
            advanced = now_us;
        }
        engine_step(e);
        backend_ra8d_poll();   /* 遅延開始の再試行と滞留の監視 (実機の形) */
        usleep(50);
    }

    uint32_t presents = 0, ok = 0, late = 0, contention = 0, other = 0;
    uint32_t underrun = 0;
    int64_t max_delay = 0;
    uint32_t log_count = engine_log_count(e);
    for (uint32_t i = 0; i < log_count; i++)
    {
        const exec_log_t * l = engine_log(e, i);
        if (l->action == EV_PRESENT)
        {
            presents++;
            if (l->delay > max_delay) max_delay = l->delay;
            switch (l->result)
            {
                case RES_OK:         ok++; break;
                case RES_LATE:       late++; break;
                case RES_CONTENTION: contention++; break;
                default:             other++; break;
            }
        }
        if (l->result == RES_DATA_UNDERRUN) underrun++;
    }
    printf("host_stub_run: done=%d presents=%u ok=%u late=%u contention=%u "
           "other=%u underrun=%u max_delay=%lld log=%u\n",
           engine_all_done(e), presents, ok, late, contention, other,
           underrun, (long long) max_delay, log_count);
    fflush(stdout);
    return engine_all_done(e) ? 0 : 1;
}

/* ---------------- main ---------------- */

int main(int argc, char ** argv)
{
    uint16_t port = 0;
    int idle_ms = 20000;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
            port = (uint16_t) strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc)
            idle_ms = (int) strtol(argv[++i], NULL, 0);
    }
    if (port == 0) { fprintf(stderr, "--port required\n"); return 2; }

    /* モックFSPとバックエンドの初期化 (FLAG は非活性=High で待機) */
    mock_reset();
    R_PORT5->PODR |= (uint16_t) (1u << 9);
    R_PORT5->PIDR |= (uint16_t) (1u << 9);

    backend_ra8d_cfg_t cfg;
    backend_ra8d_cfg_defaults(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    if (backend_ra8d_init_status() != 0)
    {
        backend_ra8d_init_error_t err;
        backend_ra8d_init_error(&err);
        fprintf(stderr, "host_stub_run: backend init failed (api=%d inst=%d "
                "err=%d)\n", err.api, err.instance, err.err);
        return 2;
    }

    /* 受信スタブを生成し、有効化する */
    rx_stub_create();
    g_rx_stub_enable = 1;

    /* バス配線スレッド */
    pthread_t wire;
    g_wire_stop = 0;
    if (pthread_create(&wire, NULL, wire_thread, NULL) != 0)
    {
        fprintf(stderr, "host_stub_run: wire thread failed\n");
        return 2;
    }

    udp_chan_t ch;
    if (udp_bind_port(&ch, port) != 0)
    {
        fprintf(stderr, "bind failed\n");
        return 2;
    }
    static ev_t ev_buf[40000];
    static uint16_t word_buf[300000];
    static ra8d_sim_app_t app;
    app_init(&app, ev_buf, 40000u, word_buf, 300000u);
    printf("host_stub_run: listening on port %u (RA8D backend + rx stub)\n",
           port);
    fflush(stdout);

    static uint8_t dgram[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD + 64];
    int rc = 1;
    for (;;)
    {
        int n = udp_recv_frame(&ch, dgram, sizeof(dgram), idle_ms);
        if (n == 0)
        {
            printf("host_stub_run: idle timeout -- exit\n");
            udp_close(&ch);
            g_wire_stop = 1;
            return 1;
        }
        if (n < 0) { fprintf(stderr, "recv error\n"); udp_close(&ch); return 2; }
        app_event_t ev = app_feed_from(&app, udp_peer_token(&ch),
                                       dgram, (uint32_t) n);
        if (ev == APP_EV_COMMITTED)
        {
            printf("host_stub_run: table committed (events=%u words=%u)\n",
                   app.tb.ev_received, app.tb.words_received);
            fflush(stdout);
        }
        else if (ev == APP_EV_STARTED)
        {
            printf("host_stub_run: START accepted (CRC verified)\n");
            fflush(stdout);
            break;
        }
        else if (ev == APP_EV_WRONG_PEER)
        {
            printf("host_stub_run: frame from another peer ignored "
                   "(wrong_peer=%u)\n", app.wrong_peer_frames);
            fflush(stdout);
        }
        else if (ev == APP_EV_BUSY)
        {
            printf("host_stub_run: frame during run ignored (busy=%u)\n",
                   app.busy_frames);
            fflush(stdout);
        }
        else if (ev == APP_EV_REJECTED)
        {
            printf("host_stub_run: transfer rejected: tb_result=%d at "
                   "frame %u -- SAFE STOP\n", (int) app.last_result,
                   app.frames);
            udp_close(&ch);
            g_wire_stop = 1;
            return 1;
        }
    }

    engine_t * eng = NULL;
    rc = run_with_ra8d_backend(&app.tb, &be, &eng);
    if (NULL == eng)
    {
        fprintf(stderr, "host_stub_run: runner failed: %d\n", rc);
        udp_close(&ch);
        g_wire_stop = 1;
        return 1;
    }

    g_emit_chan = &ch;
    uint32_t sent = app_emit_execlog(&app, eng, udp_emit, NULL, 1);
    printf("host_stub_run: execlog sent (%u entries)\n", sent);
    (void) app_emit_logsummary(&app, eng, udp_emit, NULL, 1, 0);
    fflush(stdout);

    /* スタブ側の結果 (PC 側の EXECLOG と突き合わせる対象) */
    usleep(200000);   /* スタブタスクの最終スナップショットを待つ */
    backend_ra8d_status_t bst;
    backend_ra8d_status(&bst);
    printf("host_stub_run: backend presents_started=%u presents_completed=%u "
           "words_served=%u stall_events=%u claim_defers=%u\n",
           bst.presents_started, bst.presents_completed, bst.words_served,
           bst.stall_events, bst.claim_defers);
    {
        int sv = 0, dv = 0; uint32_t ix = 0;
        backend_ra8d_debug_state(&sv, &ix, &dv);
        printf("host_stub_run: backend diag arm_rejected=%u arm_miss=%u "
               "imm_starts=%u timer_starts=%u arm_timer_reject=%u "
               "flag_state=%d serving=%d idx=%u driving=%d\n",
               bst.arm_rejected, bst.arm_miss, bst.imm_starts,
               bst.timer_starts, bst.arm_timer_reject, bst.flag_state,
               sv, ix, dv);
    }
    printf("host_stub_run: stub taken=%u words_read=%llu total_msgs=%llu "
           "resync_drops=%u pattern_errors=%u has_first_error=%d\n",
           g_rx_stub_taken,
           (unsigned long long) g_rx_stub_stats.words_read,
           (unsigned long long) g_rx_stub_stats.total_msgs,
           g_rx_stub_stats.resync_drops, g_rx_stub_stats.pattern_errors,
           (int) g_rx_stub_stats.has_first_error);
    for (uint32_t i = 0; i < 4u; i++)
    {
        const rx_kind_stats_t * k = &g_rx_stub_stats.kind[i];
        if (k->code != 0u)
        {
            printf("host_stub_run: stub kind 0x%X received=%u lost=%u "
                   "dup_ooo=%u synced=%d last_seq=%u\n",
                   k->code, k->received, k->lost, k->dup_ooo,
                   (int) k->synced, k->last_seq);
        }
    }
    printf("host_stub_run: stub words (n=%u):", g_rx_stub_words_n);
    for (uint32_t i = 0; i < g_rx_stub_words_n && i < 32u; i++)
        printf(" %04X", g_rx_stub_words[i]);
    printf("\n");
    fflush(stdout);

    udp_close(&ch);
    g_wire_stop = 1;
    pthread_join(wire, NULL);
    return rc;
}
