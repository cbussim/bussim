/*
 * predict.c - 検証器モデルによる静的予測（機数別比較用の運用ツール）
 *
 * 生成だけを行い、seq_validate の対向機モデル（直列化再評価、
 * 実行ステップ粒度つき）で待ち行列ピーク・最大遅延・超過予測を
 * 出す。実行はしない。
 *
 * 使い方： predict [--targets N] [--replies N] [--rate 0.14]
 *          [--step 10] [--tol 200]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_validate.h"
#include "seqgen.h"

static ev_t ev_buf[45000];
static uint16_t word_buf[160000];
static vf_t finds[16];

int main(int argc, char ** argv)
{
    uint32_t targets = 900, replies = 3;
    double rate = 0.14;
    uint32_t step = 10, tol = 200;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--targets") == 0 && i + 1 < argc)
            targets = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--replies") == 0 && i + 1 < argc)
            replies = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc)
            rate = strtod(argv[++i], NULL);
        else if (strcmp(argv[i], "--step") == 0 && i + 1 < argc)
            step = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--tol") == 0 && i + 1 < argc)
            tol = (uint32_t)strtoul(argv[++i], NULL, 0);
    }
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    cfg.n_targets = targets;
    cfg.replies_per = replies;
    seqgen_out_t g;
    memset(&g, 0, sizeof(g));
    g.events = ev_buf;
    g.events_cap = 45000;
    g.words = word_buf;
    g.words_cap = 160000;
    if (seqgen_generate(&cfg, &g) != 0) {
        fprintf(stderr, "generate failed\n");
        return 2;
    }
    sv_input_t in;
    memset(&in, 0, sizeof(in));
    in.descs = g.descs;
    in.n_descs = 3;
    in.total_words = g.n_words;
    in.resident_event_cap = 6400;
    in.stream_region_bytes = 150000;
    in.profile_setup_us = 1;
    in.backend_min_interval_us = 1;
    in.arm_lead_us = 2000;
    in.peer_rate_words_per_us = rate;
    in.peer_response_delay_us = 0;
    in.step_us = step;
    in.late_tol_us = tol;
    in.scan_us = cfg.scan_us;
    sv_summary_t sum;
    seq_validate(&in, finds, 16, &sum);
    printf("predict targets=%u msgs=%u events=%u words=%u "
           "model: queue=%u max_delay=%lld late=%u errors=%u\n",
           targets, g.n_msgs, g.n_events, g.n_words,
           sum.model_max_queue, (long long)sum.model_max_delay,
           sum.model_late_count, sum.n_errors);
    return 0;
}
