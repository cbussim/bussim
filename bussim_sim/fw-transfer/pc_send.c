/*
 * pc_send.c - PC側送信プログラム（ホスト版）
 *
 * シーケンスを生成し、v0.5 フレーム列をファイルへ書き出す。
 * 実環境では sink が UDP 送信になる。C# エディタ（Phase 3）は
 * このワイヤ形式を実装する側であり、本プログラムが参照実装。
 *
 * 使い方： pc_send [frames.bin] [--targets N] [--replies N]
 *          [--words N] [--seed N] [--dist ems|uniform]
 *          [--sweep N] [--scan-us N]
 *          [--udp HOST:PORT [--reply-port N] [--execlog-out FILE]]
 *             UDP モードでは frames.bin は書かず、フレームを
 *             データグラムで送り、EXECLOG を回収して保存する。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_sender.h"
#include "udp_io.h"

static int file_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    FILE * f = (FILE *)ctx;
    return fwrite(frame, 1, len, f) == len ? 0 : -1;
}

static udp_chan_t g_udp;
static int udp_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    return udp_send_frame(&g_udp, frame, len);
}

int main(int argc, char ** argv)
{
    const char * out_path = "frames.bin";
    const char * udp_target = NULL;   /* "HOST:PORT" */
    const char * execlog_out = NULL;
    uint16_t reply_port = 0;
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--udp") == 0 && i + 1 < argc)
            udp_target = argv[++i];
        else if (strcmp(argv[i], "--reply-port") == 0 && i + 1 < argc)
            reply_port = (uint16_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--execlog-out") == 0 && i + 1 < argc)
            execlog_out = argv[++i];
        if (strcmp(argv[i], "--targets") == 0 && i + 1 < argc)
            cfg.n_targets = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--replies") == 0 && i + 1 < argc)
            cfg.replies_per = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--words") == 0 && i + 1 < argc)
            cfg.words_per_msg = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
            cfg.seed = strtoull(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--sweep") == 0 && i + 1 < argc)
            cfg.sweep_every = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--scan-us") == 0 && i + 1 < argc)
            cfg.scan_us = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--dist") == 0 && i + 1 < argc) {
            const char * d = argv[++i];
            cfg.dist = (strcmp(d, "uniform") == 0) ? SEQGEN_UNIFORM
                                                   : SEQGEN_EMS6;
        }
        else if (argv[i][0] != '-')
            out_path = argv[i];
    }

    /* 容量の上限見積もり */
    uint32_t max_msgs = cfg.n_targets * cfg.replies_per
                      + cfg.n_targets * cfg.replies_per
                        / (cfg.sweep_every ? cfg.sweep_every : 1u) + 16u;
    seqgen_out_t gen;
    memset(&gen, 0, sizeof(gen));
    gen.events_cap = max_msgs * 2u + 256u;
    gen.words_cap = max_msgs * cfg.words_per_msg;
    gen.events = (ev_t *)malloc(sizeof(ev_t) * gen.events_cap);
    gen.words = (uint16_t *)malloc(sizeof(uint16_t) * gen.words_cap);
    if (gen.events == NULL || gen.words == NULL) {
        fprintf(stderr, "alloc failed\n");
        return 2;
    }
    int rc = seqgen_generate(&cfg, &gen);
    if (rc != 0) {
        fprintf(stderr, "generate failed: %d\n", rc);
        return 2;
    }

    uint32_t tcrc = 0, dcrc = 0;
    if (udp_target != NULL) {
        char host[64];
        unsigned uport = 0;
        const char * colon = strrchr(udp_target, ':');
        if (colon == NULL || (size_t)(colon - udp_target) >= sizeof(host)) {
            fprintf(stderr, "--udp expects HOST:PORT\n");
            return 2;
        }
        memcpy(host, udp_target, (size_t)(colon - udp_target));
        host[colon - udp_target] = '\0';
        uport = (unsigned)strtoul(colon + 1, NULL, 0);
        if (udp_set_target(&g_udp, host, (uint16_t)uport, reply_port) != 0) {
            fprintf(stderr, "udp setup failed\n");
            return 2;
        }
        rc = seq_send_all(udp_sink, NULL, &gen, &tcrc, &dcrc);
        if (rc != 0) {
            fprintf(stderr, "udp send failed: %d\n", rc);
            return 2;
        }
        printf("pc_send: targets=%u msgs=%u events=%u words=%u "
               "table_crc32=%08x data_crc32=%08x -> udp %s\n",
               cfg.n_targets, gen.n_msgs, gen.n_events, gen.n_words,
               tcrc, dcrc, udp_target);
        if (execlog_out != NULL) {
            FILE * lf = fopen(execlog_out, "wb");
            if (lf == NULL) {
                fprintf(stderr, "cannot open %s\n", execlog_out);
                return 2;
            }
            static uint8_t dg[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD + 64];
            uint32_t recs = 0, dgrams = 0;
            uint32_t expect_start = 0;   /* チャンク開始位置の照合 */
            int gap = 0;
            int terminated = 0;
            uint32_t declared_total = 0;
            for (;;) {
                int n = udp_recv_frame(&g_udp, dg, sizeof(dg),
                                       dgrams ? 500 : 15000);
                if (n <= 0) break;
                if (n >= 13 && dg[2] == SEQ_TYPE_EXECLOG) {
                    uint32_t start = seq_get_u32(dg + 5);
                    uint16_t cnt = seq_get_u16(dg + 5 + 4);
                    fwrite(dg, 1, (size_t)n, lf);
                    dgrams++;
                    if (cnt == 0) {
                        terminated = 1;
                        declared_total = start;  /* 終端は総数を運ぶ */
                        break;
                    }
                    if (start != expect_start) gap = 1;
                    expect_start = start + cnt;
                    recs += cnt;
                }
            }
            /* 集計フレーム（終端の直後に1フレーム）は短い猶予で待つ。
             * 旧版ファームでは届かないため、無くても回収は成立 */
            if (terminated) {
                for (int g = 0; g < 3; g++) {
                    int n = udp_recv_frame(&g_udp, dg, sizeof(dg), 200);
                    if (n <= 0) break;
                    uint8_t type; const uint8_t * pl;
                    uint32_t plen, consumed;
                    if (seq_frame_parse(dg, (uint32_t) n, &type, &pl,
                                        &plen, &consumed) != 0)
                        continue;
                    if (type == SEQ_TYPE_LOGSUM &&
                        plen >= SEQ_LOGSUM_SIZE) {
                        engine_log_summary_t sm; int t3 = 0;
                        seq_logsum_unpack(pl, &sm, &t3);
                        printf("pc_send: logsummary total=%u "
                               "abnormal=%u max_delay=%lld "
                               "det_peak=%u det_abn=%u dropped=%u "
                               "tier3=%d\n",
                               sm.total, sm.abnormal_total,
                               (long long) sm.max_delay,
                               sm.peak_detail_recorded,
                               sm.abnormal_detail_recorded,
                               sm.abnormal_detail_dropped, t3);
                        break;
                    }
                }
            }
            fclose(lf);
            int complete = terminated && !gap && recs == declared_total;
            printf("pc_send: execlog collected: %u records in %u frames "
                   "(%s) -> %s\n", recs, dgrams,
                   complete ? "complete"
                            : (terminated ? "INCOMPLETE - gap or count mismatch"
                                          : "TIMEOUT - incomplete"),
                   execlog_out);
            udp_close(&g_udp);
            free(gen.events);
            free(gen.words);
            return complete ? 0 : 1;
        }
        udp_close(&g_udp);
        free(gen.events);
        free(gen.words);
        return 0;
    }

    FILE * f = fopen(out_path, "wb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", out_path);
        return 2;
    }
    rc = seq_send_all(file_sink, f, &gen, &tcrc, &dcrc);
    long bytes = ftell(f);
    fclose(f);
    if (rc != 0) {
        fprintf(stderr, "send failed: %d\n", rc);
        return 2;
    }
    printf("pc_send: targets=%u msgs=%u events=%u words=%u "
           "table_crc32=%08x data_crc32=%08x frames_bytes=%ld -> %s\n",
           cfg.n_targets, gen.n_msgs, gen.n_events, gen.n_words,
           tcrc, dcrc, bytes, out_path);
    free(gen.events);
    free(gen.words);
    return 0;
}
