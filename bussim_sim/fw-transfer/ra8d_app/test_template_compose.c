/*
 * test_template_compose.c -- テンプレート方式の装置側経路の検証
 *
 * PC 送信（seq_send_template）→ 構築器（table_builder）→
 * 装置側構成（template_compose、グルーの変換に相当）→
 * エンジン実行、の全経路をホストで通し、提示語列が PC 側正本
 * （seqgen_template の正本形）と全件一致することと、3 段階記録の
 * 集計（ピーク詳細 2,320 件、欠落なし）が成り立つことを確認する。
 * 時刻はグルーと同じく ×120 カウントへ換算して扱う。
 */
#include "engine.h"
#include "provider_template.h"
#include "template_compose.h"
#include "seqgen_template.h"
#include "seq_sender.h"
#include "table_builder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EV_CAP 32768u
#define WD_CAP 65536u
#define SCALE 120u

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* ---- フレーム収集 sink ---- */
static uint8_t s_frames[512][SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
static uint32_t s_frame_len[512];
static uint32_t s_n_frames;
static int mem_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    if (s_n_frames >= 512) return -1;
    memcpy(s_frames[s_n_frames], frame, len);
    s_frame_len[s_n_frames] = len;
    s_n_frames++;
    return 0;
}

/* ---- 捕捉用バックエンド（カウント単位） ---- */
typedef struct
{
    uint64_t now, served;
    int active; uint32_t done, len;
    const uint16_t *words_buf;
    struct { uint32_t offset, length; uint16_t w[16]; uint64_t at; }
        cap[8192];
    int n_cap;
} tbe_t;
static uint64_t tbe_now(void *c) { return ((tbe_t *)c)->now; }
static void tbe_present(void *c, uint16_t r, uint32_t o, uint32_t l)
{
    tbe_t * b = (tbe_t *)c; (void)r;
    if (b->n_cap < 8192)
    {
        b->cap[b->n_cap].offset = o; b->cap[b->n_cap].length = l;
        b->cap[b->n_cap].at = b->now;
        for (uint32_t j = 0; j < l && j < 16u; j++)
            b->cap[b->n_cap].w[j] = b->words_buf[o + j];
        b->n_cap++;
    }
    b->active = 1; b->done = 0; b->len = l;
}
static void tbe_clear(void *c) { ((tbe_t *)c)->active = 0; }
static uint64_t tbe_served(void *c) { return ((tbe_t *)c)->served; }
static void tbe_irq(void *c, int l, int v) { (void)c; (void)l; (void)v; }
static void tbe_advance(tbe_t *b, uint64_t dt)
{
    b->now += dt;
    if (b->active && b->done < b->len) { b->done++; b->served++; }
}

int main(void)
{
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    seqgen_template_out_t out;
    memset(&out, 0, sizeof(out));
    out.base_events   = (ev_t *)malloc(sizeof(ev_t) * EV_CAP);
    out.diff_events   = (ev_t *)malloc(sizeof(ev_t) * EV_CAP);
    out.canon_events  = (ev_t *)malloc(sizeof(ev_t) * EV_CAP);
    out.sector_events = (ev_t *)malloc(sizeof(ev_t) * EV_CAP);
    out.health_events = (ev_t *)malloc(sizeof(ev_t) * EV_CAP);
    out.words         = (uint16_t *)malloc(sizeof(uint16_t) * WD_CAP);
    out.canon_words   = (uint16_t *)malloc(sizeof(uint16_t) * WD_CAP);
    out.skip_bits     = (uint8_t *)malloc(8192);
    int rc = seqgen_template_generate(&cfg, &out, EV_CAP, WD_CAP);
    CHECK(rc == 0, "generate rc=%d", rc);
    if (rc != 0) return 1;

    /* ---- 送信 → 構築 ---- */
    s_n_frames = 0;
    rc = seq_send_template(mem_sink, NULL, &out, NULL, NULL);
    CHECK(rc == 0, "send_template rc=%d", rc);
    static ev_t evb[8192];
    static uint16_t wb[32768];
    static tb_t tb;
    tb_init(&tb, evb, 8192, wb, 32768);
    tb_result_t last = TB_OK;
    for (uint32_t i = 0; i < s_n_frames; i++)
    {
        tb_result_t r = tb_frame(&tb, s_frames[i], s_frame_len[i]);
        if (r != TB_OK && r != TB_COMMITTED) last = r;
    }
    CHECK(last == TB_OK, "tb build failed: %d", (int)last);
    CHECK(tb.state == TB_ST_COMMITTED, "tb committed");

    /* ---- グルー相当の変換（記述子解決＋時刻換算） ---- */
    uint32_t n = tb_seq_count(&tb);
    CHECK(n == 4, "4 sequences loaded, got %u", n);
    static seq_desc_t descs[ENGINE_MAX_SEQ];
    memcpy(descs, tb_descs(&tb), sizeof(seq_desc_t) * n);
    for (uint32_t d = 0; d < n; d++)
    {
        uint32_t cnt = 0;
        const ev_t * evs = tb_seq_events(&tb, d, &cnt);
        descs[d].events = evs;
        ev_t * mut = (ev_t *)evs;
        for (uint32_t i = 0; i < cnt; i++) mut[i].time *= SCALE;
    }
    uint32_t loaded0 = 0;
    const uint16_t * words0 = NULL;
    for (uint32_t r = 0; r < tb_region_count(&tb); r++)
        if (tb_region_id(&tb, r) == 0)
        { words0 = tb_region_words(&tb, r, &loaded0); break; }
    CHECK(words0 != NULL && loaded0 == out.n_words,
          "region0 words loaded=%u", loaded0);

    /* ---- 構成 ---- */
    static provider_template_t prov;
    static event_source_t src;
    static uint8_t skip_bits[400];
    uint32_t cap3 = 0;
    int tc = template_compose(descs, &n, (uint16_t *)words0, loaded0,
                              &prov, &src, skip_bits, sizeof(skip_bits),
                              &cap3);
    CHECK(tc == 1, "compose rc=%d", tc);
    CHECK(n == 3, "descs after compose: %u", n);
    CHECK(cap3 == 8192u - 2320u - 256u, "tier3 cap=%u", cap3);

    /* ---- エンジン実行 ---- */
    region_desc_t regs[] = {
        { .id = 0, .capacity_words = out.n_words,
          .loaded_words = out.n_words, .generation = 1, .owner_seq = -1 },
    };
    tbe_t be; memset(&be, 0, sizeof(be));
    be.words_buf = words0;
    backend_t bk;
    bk.now64 = tbe_now; bk.present_arm = NULL; bk.present = tbe_present;
    bk.present_clear = tbe_clear; bk.served_total = tbe_served;
    bk.irq_set = tbe_irq; bk.ctx = &be;
    engine_t * e = engine_create(&bk, descs, n, NULL, 0, regs, 1);
    CHECK(e != NULL, "engine_create");
    if (e == NULL) return 1;
    CHECK(engine_validate(e) == 0, "validate: %s", engine_last_errors(e));
    engine_set_log_tier3(e, cap3);
    engine_set_timing(e, 200u * SCALE, 0);
    engine_start(e, 0);
    int guard = 0;
    while (!engine_all_done(e) && be.now < (uint64_t)cfg.scan_us * SCALE
           + 1000000u && guard++ < 4000000)
    {
        tbe_advance(&be, 5u * SCALE);
        engine_step(e);
    }
    CHECK(engine_all_done(e), "run completes");
    CHECK(!engine_supply_error(e), "no supply error");

    /* ---- 正本比較 ---- */
    uint32_t n_canon_pres = 0;
    for (uint32_t i = 0; i < out.n_canon_events; i++)
        if (out.canon_events[i].action == EV_PRESENT) n_canon_pres++;
    CHECK((uint32_t)be.n_cap == n_canon_pres,
          "presented %d vs canon %u", be.n_cap, n_canon_pres);
    uint32_t ci = 0, bad_words = 0, bad_time = 0;
    for (uint32_t i = 0; i < out.n_canon_events; i++)
    {
        const ev_t * cp = &out.canon_events[i];
        if (cp->action != EV_PRESENT) continue;
        if (ci >= (uint32_t)be.n_cap) break;
        for (uint32_t j = 0; j < cfg.words_per_msg; j++)
            if (be.cap[ci].w[j] != out.canon_words[cp->offset + j])
            { bad_words++; break; }
        int64_t d = (int64_t)be.cap[ci].at
                  - (int64_t)(cp->time * SCALE);
        if (d < 0 || d > 5000 * (int64_t)SCALE) bad_time++;
        ci++;
    }
    CHECK(bad_words == 0, "word mismatches: %u", bad_words);
    CHECK(bad_time == 0, "time mismatches: %u", bad_time);

    /* ---- 3 段階記録の集計 ---- */
    engine_log_summary_t s;
    engine_log_summary(e, &s);
    uint32_t expect_total = out.n_canon_events + out.n_sector_events
                          + out.n_health_events;
    printf("summary: total=%u (expect %u) peak_det=%u abn=%u "
           "abn_det=%u dropped=%u log=%u\n",
           s.total, expect_total, s.peak_detail_recorded,
           s.abnormal_total, s.abnormal_detail_recorded,
           s.abnormal_detail_dropped, engine_log_count(e));
    CHECK(s.total == expect_total, "summary total");
    CHECK(s.peak_detail_recorded == 2320u,
          "peak details fully recorded: %u", s.peak_detail_recorded);
    CHECK(s.abnormal_detail_dropped == 0 && !s.detail_overflow,
          "no dropped details");
    CHECK(engine_log_count(e) ==
          s.peak_detail_recorded + s.abnormal_detail_recorded,
          "stored = peak + abnormal details");
    CHECK(s.abnormal_detail_recorded + s.abnormal_detail_in_peak
          + s.abnormal_detail_dropped == s.abnormal_total,
          "abnormal accounting identity");

    printf("template-compose: %s (failures=%d)\n",
           failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
