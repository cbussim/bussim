/*
 * test_validate.c - 静的検証器（段階4）の自動テスト
 *
 * 正常系：900件標準シーケンス＋BUS-16 標準バインディング
 * 異常系：容量超過、間隔違反、未配線ピン、二重割当、幅不一致、
 *        対向機条件なしの評価無効
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_validate.h"
#include "seqgen.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL: %s (line %d)\n", msg, __LINE__); } \
} while (0)

static const vf_t * find_rule(const vf_t * f, uint32_t n, const char * rule,
                              vf_sev_t sev)
{
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(f[i].rule, rule) == 0 && f[i].sev == sev) return &f[i];
    return NULL;
}

static ev_t ev_buf[45000];
static uint16_t word_buf[160000];
static vf_t finds[64];

static sv_input_t base_input(seqgen_out_t * gen, uint32_t words)
{
    sv_input_t in;
    memset(&in, 0, sizeof(in));
    in.descs = gen->descs;
    in.n_descs = 3;
    in.total_words = words;
    in.resident_event_cap = 6400;      /* SRAM 案A の上限規模 */
    in.stream_region_bytes = 150000;   /* 案A の列領域 */
    in.streaming_supported = 0;
    in.profile_setup_us = 1;           /* 仮値（実値は U-T1 で確定） */
    in.backend_min_interval_us = 1;
    in.arm_lead_us = 2000;
    in.peer_rate_words_per_us = 0.14;  /* 7語 / 50µs */
    in.peer_response_delay_us = 0;
    in.step_us = 10;                   /* ホスト実行のステップ粒度 */
    in.late_tol_us = 200;
    in.scan_us = 4000000;
    return in;
}

static seqgen_out_t gen_with(uint32_t targets, uint32_t replies)
{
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
        printf("FAIL: seqgen %u/%u\n", targets, replies);
        exit(2);
    }
    return g;
}

int main(void)
{
    /* ---------- 1. 標準900件：エラーなし、モデルは実績と一致 ---------- */
    {
        seqgen_out_t g = gen_with(900, 3);
        sv_input_t in = base_input(&g, g.n_words);
        sv_summary_t sum;
        uint32_t nf = seq_validate(&in, finds, 64, &sum);
        for (uint32_t i = 0; i < nf && i < 64; i++)
            printf("  [%s/%d] %s\n", finds[i].rule, (int)finds[i].sev,
                   finds[i].detail);
        CHECK(sum.n_errors == 0, "standard 900: no errors");
        CHECK(find_rule(finds, nf, "V-305", VF_INFO) != NULL,
              "V-305 resident OK");
        CHECK(find_rule(finds, nf, "V-307", VF_WARNING) != NULL,
              "V-307 arm-lead warning present");
        CHECK(sum.model_valid && sum.model_late_count == 7 &&
              sum.model_max_delay == 264 && sum.model_max_queue == 6,
              "V-308 model reproduces late=7 max_delay=264 queue=6");
    }
    /* ---------- 2. 対向機条件なし：V-308 は評価無効 ---------- */
    {
        seqgen_out_t g = gen_with(900, 3);
        sv_input_t in = base_input(&g, g.n_words);
        in.peer_rate_words_per_us = 0.0;
        sv_summary_t sum;
        uint32_t nf = seq_validate(&in, finds, 64, &sum);
        const vf_t * f = find_rule(finds, nf, "V-308", VF_WARNING);
        CHECK(f != NULL && strstr(f->detail, "INVALID") != NULL,
              "V-308 without peer condition is invalid, not a pass");
        CHECK(!sum.model_valid, "no model without peer condition");
    }
    /* ---------- 3. 容量超過：V-305 エラー（逐次補充の合格は出さない） -- */
    {
        seqgen_out_t g = gen_with(900, 20);
        sv_input_t in = base_input(&g, g.n_words);
        sv_summary_t sum;
        uint32_t nf = seq_validate(&in, finds, 64, &sum);
        const vf_t * f = find_rule(finds, nf, "V-305", VF_ERROR);
        CHECK(f != NULL && strstr(f->detail, "NOT implemented") != NULL,
              "V-305 oversize is an error; no streaming pass");
        CHECK(sum.n_errors >= 1, "oversize counted as error");
    }
    /* ---------- 4. 逐次補充の静的確認（仕組みありと仮定した入力） ---- */
    {
        seqgen_out_t g = gen_with(900, 3);
        sv_input_t in = base_input(&g, g.n_words);
        in.resident_event_cap = 100;   /* 常駐では入らない条件にする */
        in.streaming_supported = 1;
        in.stream_window_words = 2000;
        in.stream_rate_words_per_us = 1.0;
        sv_summary_t sum;
        uint32_t nf = seq_validate(&in, finds, 64, &sum);
        CHECK(find_rule(finds, nf, "V-305", VF_INFO) != NULL,
              "V-305 streaming static check passes with enough window/rate");
        in.stream_window_words = 100;
        nf = seq_validate(&in, finds, 64, &sum);
        CHECK(find_rule(finds, nf, "V-305", VF_ERROR) != NULL,
              "V-305 streaming fails with a small window");
    }
    /* ---------- 5. V-204 / V-306：同一信号の間隔 ---------- */
    {
        static ev_t evs[4];
        memset(evs, 0, sizeof(evs));
        for (int i = 0; i < 4; i++) {
            evs[i].ev_id = (uint32_t)i + 1;
            evs[i].action = EV_IRQ_SET;
            evs[i].time_kind = TK_ABS;
            evs[i].aux = 0;
        }
        evs[0].time = 1000; evs[1].time = 1001;   /* 間隔 1µs */
        evs[2].time = 5000; evs[3].time = 5000;   /* 間隔 0µs */
        seq_desc_t d = { .seq_id = 1, .arb_prio = 1, .events = evs,
                         .n_events = 4 };
        sv_input_t in;
        memset(&in, 0, sizeof(in));
        in.descs = &d;
        in.n_descs = 1;
        in.resident_event_cap = 6400;
        in.stream_region_bytes = 150000;
        in.profile_setup_us = 2;
        in.backend_min_interval_us = 1;
        in.scan_us = 4000000;
        sv_summary_t sum;
        uint32_t nf = seq_validate(&in, finds, 64, &sum);
        CHECK(find_rule(finds, nf, "V-204", VF_ERROR) != NULL,
              "V-204 fires on 1us gap < 2us setup");
        CHECK(find_rule(finds, nf, "V-306", VF_ERROR) != NULL,
              "V-306 fires on 0us gap < 1us backend min");
    }
    /* ---------- 6. バインディング：標準は未確認警告のみ ---------- */
    {
        pin_cap_t board[64];
        uint32_t nb = sv_board_ra8d(board, 64);
        binding_t binds[64];
        uint32_t nbd = sv_binding_ssr_bus16(binds, 64);
        sv_summary_t sum;
        uint32_t nf = sv_check_bindings(binds, nbd, board, nb, 16, 14,
                                        finds, 64, &sum);
        for (uint32_t i = 0; i < nf && i < 64; i++)
            printf("  [%s/%d] %s\n", finds[i].rule, (int)finds[i].sev,
                   finds[i].detail);
        CHECK(sum.n_errors == 0, "standard binding: no errors");
        CHECK(sum.n_warnings == 2,
              "standard binding: exactly the 2 unconfirmed warnings "
              "(PA01 ICU = U-T4, P206 GTIOC)");
    }
    /* ---------- 7. バインディング異常系 ---------- */
    {
        pin_cap_t board[64];
        uint32_t nb = sv_board_ra8d(board, 64);
        binding_t binds[64];
        uint32_t nbd = sv_binding_ssr_bus16(binds, 64);
        sv_summary_t sum;
        /* 7a: NOTIFY を未配線 P801 へ */
        for (uint32_t i = 0; i < nbd; i++)
            if (strcmp(binds[i].signal, "NOTIFY") == 0)
                binds[i].pin = "P801";
        uint32_t nf = sv_check_bindings(binds, nbd, board, nb, 16, 14,
                                        finds, 64, &sum);
        CHECK(find_rule(finds, nf, "V-205", VF_ERROR) != NULL &&
              sum.n_errors >= 1, "unrouted pin is an error");
        /* 7b: HC_RESP を P509 に（二重割当） */
        nbd = sv_binding_ssr_bus16(binds, 64);
        for (uint32_t i = 0; i < nbd; i++)
            if (strcmp(binds[i].signal, "HC_RESP") == 0)
                binds[i].pin = "P509";
        nf = sv_check_bindings(binds, nbd, board, nb, 16, 14, finds, 64,
                               &sum);
        CHECK(sum.n_errors >= 1, "double assignment is an error");
        /* 7c: DATA を15本に（幅不一致） */
        nbd = sv_binding_ssr_bus16(binds, 64);
        nf = sv_check_bindings(binds, nbd - 20, board, nb, 16, 14,
                               finds, 64, &sum);
        CHECK(sum.n_errors >= 1, "dropping bindings breaks width check");
    }

    printf("test_validate: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
