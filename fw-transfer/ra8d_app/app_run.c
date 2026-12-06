/*
 * app_run.c - 装置側アプリ核のホスト用ハーネス（段階5）
 *
 * UDP でフレーム列を受け、ra8d_sim_app を駆動する。START が
 * 受理されたらホスト模擬バックエンドで実行し、EXECLOG を
 * UDP で送り返す（終端マーカーつき）。RA8D 実機では、この
 * ハーネスの役割を FSP 側グルー＋実時間エンジンが担う。
 *
 * rx_run（ファイル媒体）は回帰のため不変とし、本プログラム
 * が UDP 経路の参照実装となる。
 *
 * 使い方： app_run --port N [--rate 0.14] [--ev-cap 6400]
 *          [--word-cap 262144] [--tlimit 6000000] [--idle-ms 15000]
 * 終了コード： 0=実行完了、1=拒否または未完了、2=引数・初期化
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../udp_io.h"
#include "../seq_run.h"
#include "ra8d_sim_app.h"

static udp_chan_t * g_emit_chan;
static int udp_emit(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    return udp_send_frame(g_emit_chan, frame, len);
}

int main(int argc, char ** argv)
{
    uint16_t port = 0;
    double rate = 0.14;
    uint32_t ev_cap = 6400, word_cap = 262144;
    uint64_t tlimit = 6000000;
    int idle_ms = 15000;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
            port = (uint16_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc)
            rate = strtod(argv[++i], NULL);
        else if (strcmp(argv[i], "--ev-cap") == 0 && i + 1 < argc)
            ev_cap = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--word-cap") == 0 && i + 1 < argc)
            word_cap = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--tlimit") == 0 && i + 1 < argc)
            tlimit = strtoull(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--idle-ms") == 0 && i + 1 < argc)
            idle_ms = (int)strtol(argv[++i], NULL, 0);
    }
    if (port == 0) { fprintf(stderr, "--port required\n"); return 2; }

    udp_chan_t ch;
    if (udp_bind_port(&ch, port) != 0) {
        fprintf(stderr, "bind failed\n");
        return 2;
    }
    static ev_t ev_buf[40000];
    static uint16_t word_buf[300000];
    if (ev_cap > 40000u || word_cap > 300000u) {
        fprintf(stderr, "cap exceeds this host build's buffers\n");
        return 2;
    }
    static ra8d_sim_app_t app;
    app_init(&app, ev_buf, ev_cap, word_buf, word_cap);
    printf("app_run: listening on UDP %u (rate=%.3f)\n", port, rate);
    fflush(stdout);

    static uint8_t dgram[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD + 64];
    int started = 0;
    struct timespec t_accept = {0, 0};
    for (;;) {
        int n = udp_recv_frame(&ch, dgram, sizeof(dgram), idle_ms);
        if (n == 0) {
            printf("app_run: idle timeout -- exit (started=%d)\n", started);
            udp_close(&ch);
            return 1;
        }
        if (n < 0) { fprintf(stderr, "recv error\n"); udp_close(&ch); return 2; }
        app_event_t ev = app_feed_from(&app, udp_peer_token(&ch),
                                       dgram, (uint32_t)n);
        if (ev == APP_EV_COMMITTED) {
            printf("app_run: table committed (events=%u words=%u)\n",
                   app.tb.ev_received, app.tb.words_received);
            fflush(stdout);
        } else if (ev == APP_EV_STARTED) {
            started = 1;
            clock_gettime(CLOCK_MONOTONIC, &t_accept);
            printf("app_run: START accepted (CRC verified)\n");
            fflush(stdout);
            break;
        } else if (ev == APP_EV_WRONG_PEER) {
            printf("app_run: frame from another peer ignored "
                   "(session fixed, wrong_peer=%u)\n",
                   app.wrong_peer_frames);
            fflush(stdout);
        } else if (ev == APP_EV_BUSY) {
            printf("app_run: frame during run ignored (busy=%u)\n",
                   app.busy_frames);
            fflush(stdout);
        } else if (ev == APP_EV_REJECTED) {
            printf("app_run: transfer rejected: tb_result=%d at frame %u "
                   "-- SAFE STOP (nothing executed)\n",
                   (int)app.last_result, app.frames);
            udp_close(&ch);
            return 1;
        }
    }

    /* START 受理→実行開始の遅延（ホストでは同一スレッドの
     * ため参考値。実機ではタスク起動遅延として測る対象） */
    struct timespec t_start;
    clock_gettime(CLOCK_MONOTONIC, &t_start);
    long start_delay_us = (t_start.tv_sec - t_accept.tv_sec) * 1000000L
                        + (t_start.tv_nsec - t_accept.tv_nsec) / 1000L;
    printf("app_run: start delay (accept->run) = %ld us (host reference)\n",
           start_delay_us);
    fflush(stdout);

    static seq_runner_t runner;
    int rc = seq_runner_exec(&runner, &app.tb, rate, tlimit);
    if (rc != 0) {
        printf("app_run: runner failed: %d\n", rc);
        udp_close(&ch);
        return 1;
    }
    const seq_run_metrics_t * m = &runner.m;
    printf("app_run: validate_err=%u done=%d end_t=%llu presents=%u ok=%u "
           "late=%u contention=%u other=%u underrun=%u max_delay=%lld "
           "served=%llu log=%u\n",
           m->validate_errors, m->all_done,
           (unsigned long long)m->end_t, m->presents, m->ok, m->late,
           m->contention, m->other, m->underrun, (long long)m->max_delay,
           (unsigned long long)m->served, m->log_count);
    fflush(stdout);

    g_emit_chan = &ch;
    uint32_t sent = app_emit_execlog(&app, runner.eng, udp_emit, NULL, 1);
    printf("app_run: execlog sent (%u entries) via UDP\n", sent);
    (void) app_emit_logsummary(&app, runner.eng, udp_emit, NULL, 1, 0);
    udp_close(&ch);
    return m->all_done ? 0 : 1;
}
