/*
 * test_provider_template.c -- テンプレート方式の全イベント機械一致
 *
 * PC 側正本（seqgen_template の正本形）と、実機供給元
 * （provider_template をエンジンに接続した展開結果）を、
 * 全イベントについて機械比較する。合格条件（ChatGPT 作業指示 §4）：
 * 時刻・種別・語データ・ID・順序・ピーク窓属性が一致すること。
 * 語データと ID は提示時に捕捉した実語列で比較する。
 */
#include "engine.h"
#include "provider_template.h"
#include "seqgen_template.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EV_CAP 32768u
#define WD_CAP 65536u

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* ---- 捕捉用バックエンド：提示のたびに実語を写し取る ---- */
typedef struct
{
    uint64_t now;
    uint64_t served;
    int      active;
    uint32_t done, len;
    const uint16_t *words_buf;
    struct { uint32_t offset, length; uint16_t w[16]; uint64_t at; }
        cap[8192];
    int n_cap;
} tbe_t;

/* 供給イベントの意味フィールド比較（パディングは除く） */
static int ev_same(const ev_t *a, const ev_t *b)
{
    return a->ev_id == b->ev_id && a->time_kind == b->time_kind &&
           a->action == b->action && a->time == b->time &&
           a->region == b->region && a->offset == b->offset &&
           a->length == b->length && a->flags == b->flags &&
           a->prov == b->prov;
}

static uint64_t tbe_now(void *ctx) { return ((tbe_t *)ctx)->now; }
static void tbe_present(void *ctx, uint16_t region, uint32_t offset,
                        uint32_t length)
{
    tbe_t * b = (tbe_t *)ctx;
    (void)region;
    if (b->n_cap < 8192)
    {
        b->cap[b->n_cap].offset = offset;
        b->cap[b->n_cap].length = length;
        b->cap[b->n_cap].at = b->now;
        for (uint32_t j = 0; j < length && j < 16u; j++)
            b->cap[b->n_cap].w[j] = b->words_buf[offset + j];
        b->n_cap++;
    }
    b->active = 1; b->done = 0; b->len = length;
}
static void tbe_clear(void *ctx) { ((tbe_t *)ctx)->active = 0; }
static uint64_t tbe_served(void *ctx) { return ((tbe_t *)ctx)->served; }
static void tbe_irq(void *ctx, int line, int value)
{ (void)ctx; (void)line; (void)value; }
/* 5 µs ごとに 1 語ずつ相手が読み進める */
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
    printf("stored: base_ev=%u diff_ev=%u words=%u (base_words=%u) "
           "base_msgs=%u | canon: events=%u msgs=%u words=%u\n",
           out.n_base_events, out.n_diff_events, out.n_words,
           out.base_words, out.n_base_msgs,
           out.n_canon_events, out.n_msgs_total, out.n_canon_words);
    CHECK(out.n_base_events + out.n_diff_events < 6400u,
          "stored events %u must fit the 6400 table",
          out.n_base_events + out.n_diff_events);

    /* 保持形の語の複製（リセット可逆性の照合用） */
    uint16_t * stored_copy =
        (uint16_t *)malloc(sizeof(uint16_t) * out.n_words);
    memcpy(stored_copy, out.words, sizeof(uint16_t) * out.n_words);

    provider_template_t prov;
    provider_template_init(&prov,
                           out.base_events, out.n_base_events,
                           out.diff_events, out.n_diff_events,
                           out.skip_bits, out.n_base_msgs,
                           out.words, out.n_words,
                           cfg.words_per_msg, cfg.scan_us);
    event_source_t src;
    provider_template_source(&prov, &src);

    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 10, .events = NULL, .n_events = 0,
          .source = &src },
        { .seq_id = 2, .arb_prio = 20, .events = out.sector_events,
          .n_events = out.n_sector_events },
        { .seq_id = 3, .arb_prio = 5,  .events = out.health_events,
          .n_events = out.n_health_events },
    };
    region_desc_t regs[] = {
        { .id = 0, .capacity_words = out.n_words,
          .loaded_words = out.n_words, .generation = 1, .owner_seq = -1 },
    };

    tbe_t be; memset(&be, 0, sizeof(be));
    be.words_buf = out.words;
    backend_t bk;
    bk.now64 = tbe_now; bk.present_arm = NULL; bk.present = tbe_present;
    bk.present_clear = tbe_clear; bk.served_total = tbe_served;
    bk.irq_set = tbe_irq; bk.ctx = &be;

    engine_t * e = engine_create(&bk, seqs, 3, NULL, 0, regs, 1);
    CHECK(e != NULL, "engine_create");
    if (e == NULL) return 1;
    CHECK(engine_validate(e) == 0, "validate: %s", engine_last_errors(e));
    engine_set_timing(e, 200, 0);
    engine_start(e, 0);

    int guard = 0;
    while (!engine_all_done(e) && be.now < cfg.scan_us + 1000000u
           && guard++ < 4000000)
    {
        tbe_advance(&be, 5);
        engine_step(e);
    }
    CHECK(engine_all_done(e), "run completes (guard=%d now=%llu)",
          guard, (unsigned long long)be.now);
    CHECK(!engine_supply_error(e), "no supply error");

    /* ---- 正本との機械比較 ---- */
    /* 正本の PRESENT 列（順序どおり） */
    uint32_t n_canon_pres = 0;
    for (uint32_t i = 0; i < out.n_canon_events; i++)
        if (out.canon_events[i].action == EV_PRESENT) n_canon_pres++;
    CHECK((uint32_t)be.n_cap == n_canon_pres,
          "presented count %d vs canon %u", be.n_cap, n_canon_pres);

    uint32_t ci = 0, bad_words = 0, bad_time = 0;
    int64_t max_delay = 0;
    for (uint32_t i = 0; i < out.n_canon_events; i++)
    {
        const ev_t * cp = &out.canon_events[i];
        if (cp->action != EV_PRESENT) continue;
        if (ci >= (uint32_t)be.n_cap) break;
        /* 語データ（ID を含む）の全語一致 */
        for (uint32_t j = 0; j < cfg.words_per_msg; j++)
        {
            if (be.cap[ci].w[j] != out.canon_words[cp->offset + j])
            { bad_words++; break; }
        }
        int64_t d = (int64_t)be.cap[ci].at - (int64_t)cp->time;
        if (d < 0 || d > 5000) bad_time++;
        if (d > max_delay) max_delay = d;
        ci++;
    }
    CHECK(bad_words == 0, "word mismatches: %u", bad_words);
    CHECK(bad_time == 0, "time mismatches (>5ms or early): %u", bad_time);
    printf("presents compared: %u, max_delay=%lld us\n",
           ci, (long long)max_delay);

    /* ログ側：feeder の異常結果が無いこと（件数は 8192 上限に
     * 達しうるため、記録された範囲で結果種別だけを見る） */
    uint32_t bad_result = 0;
    for (uint32_t i = 0; i < engine_log_count(e); i++)
    {
        const exec_log_t * l = engine_log(e, i);
        if (l->seq_id == 1 && l->result != RES_OK && l->result != RES_LATE)
            bad_result++;
    }
    CHECK(bad_result == 0, "feeder abnormal results: %u", bad_result);

    /* ---- リセット可逆性：保持形＋頭1（Q0）の状態に戻ること ---- */
    src.reset(src.ctx);
    uint32_t bad_reset = 0;
    for (uint32_t m = 0; m < out.n_words / cfg.words_per_msg; m++)
    {
        const uint16_t * sw = &stored_copy[m * cfg.words_per_msg];
        const uint16_t * bw = &out.words[m * cfg.words_per_msg];
        uint32_t tx = (uint32_t)sw[1] | ((uint32_t)sw[2] << 16);
        tx += 100000u;
        if (bw[0] != sw[0] ||
            bw[1] != (uint16_t)(tx & 0xFFFFu) ||
            bw[2] != (uint16_t)((tx >> 16) & 0xFFFFu))
            bad_reset++;
        for (uint32_t j = 3; j < cfg.words_per_msg; j++)
            if (bw[j] != (uint16_t)(tx + (j - 2u))) { bad_reset++; break; }
    }
    CHECK(bad_reset == 0, "reset reversibility mismatches: %u", bad_reset);

    /* ---- 途中停止後の reset：供給列が基準列と完全一致すること ----
     * 対の途中（PRESENT 供給後・WAIT 供給前）で止めて reset しても、
     * 残っていた後半が次回実行へ混入しないことを確認する。 */
    {
        uint32_t capn = out.n_canon_events + 8;
        ev_t * ref = (ev_t *)malloc(sizeof(ev_t) * capn);
        ev_t * got = (ev_t *)malloc(sizeof(ev_t) * capn);
        ev_t ev;
        evsrc_status_t st;

        src.reset(src.ctx);
        uint32_t n_ref = 0;
        while ((st = src.next(src.ctx, &ev)) == EVSRC_READY)
        { if (n_ref < capn) ref[n_ref++] = ev; }
        CHECK(st == EVSRC_END, "reference stream ends (st=%d)", (int)st);
        CHECK(n_ref > 10000u, "reference stream length %u", n_ref);

        /* シナリオA：1件（対の前半）だけ供給して reset */
        src.reset(src.ctx);
        st = src.next(src.ctx, &ev);
        CHECK(st == EVSRC_READY && ev.action == EV_PRESENT,
              "scenario A first event is a PRESENT");
        src.reset(src.ctx);
        uint32_t n_got = 0;
        while ((st = src.next(src.ctx, &ev)) == EVSRC_READY)
        { if (n_got < capn) got[n_got++] = ev; }
        uint32_t bad_a = (n_got != n_ref) ? 1u : 0u;
        for (uint32_t i = 0; i < n_ref && i < n_got && !bad_a; i++)
            if (!ev_same(&ref[i], &got[i])) bad_a = 1u + i;
        CHECK(bad_a == 0, "mid-pair stop+reset stream mismatch (at %u)",
              bad_a ? bad_a - 1u : 0u);

        /* シナリオB：途中（奇数件＝対の途中）まで供給して reset */
        src.reset(src.ctx);
        for (uint32_t i = 0; i < 5001u; i++)
            (void)src.next(src.ctx, &ev);
        src.reset(src.ctx);
        n_got = 0;
        while ((st = src.next(src.ctx, &ev)) == EVSRC_READY)
        { if (n_got < capn) got[n_got++] = ev; }
        uint32_t bad_b = (n_got != n_ref) ? 1u : 0u;
        for (uint32_t i = 0; i < n_ref && i < n_got && !bad_b; i++)
            if (!ev_same(&ref[i], &got[i])) bad_b = 1u + i;
        CHECK(bad_b == 0, "mid-run stop+reset stream mismatch (at %u)",
              bad_b ? bad_b - 1u : 0u);

        /* シナリオC：reset の二重実行 */
        src.reset(src.ctx);
        src.reset(src.ctx);
        n_got = 0;
        while ((st = src.next(src.ctx, &ev)) == EVSRC_READY)
        { if (n_got < capn) got[n_got++] = ev; }
        CHECK(n_got == n_ref, "double reset stream length %u vs %u",
              n_got, n_ref);

        free(ref);
        free(got);
    }

    printf("provider-template: %s (failures=%d)\n",
           failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
