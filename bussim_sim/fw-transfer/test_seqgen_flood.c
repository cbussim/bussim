/*
 * test_seqgen_flood.c - フラッド試験モードの検証（2026-11-15）
 *
 * 確認内容：
 *  F1 標準条件（900件・EMS）通常生成の回帰不変：6,075通／12,289イベント
 *     （1機あたり6回は SPEC-189 §3.2 に拠る。通数＝900×6＋(900×6)/8、
 *      イベント数＝2×通数＋139）
 *  F2 フラッド生成：メッセージ数・語数・語列が通常生成と同一
 *  F3 フラッド生成：提示イベント時刻が 0, 50, 100, ... µs の連続投入
 *  F4 フラッド生成（250機・一様）：件数と時刻列が設定どおり
 *  F5 flood_cycle_us の変更が時刻列へ反映される
 */
#include "seqgen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
    failed++; printf("  FAIL: %s\n", msg); } } while (0)

static ev_t evbuf[16384];
static uint16_t wbuf[49152];
static ev_t evbuf2[16384];
static uint16_t wbuf2[49152];

static int gen(const seqgen_cfg_t * cfg, seqgen_out_t * out,
               ev_t * ev, uint16_t * w)
{
    memset(out, 0, sizeof(*out));
    out->events = ev; out->events_cap = 16384;
    out->words = w;   out->words_cap = 49152;
    return seqgen_generate(cfg, out);
}

int main(void)
{
    seqgen_cfg_t cfg;
    static seqgen_out_t normal, flood;

    /* F1: 通常生成の回帰 */
    seqgen_default_cfg(&cfg);
    CHECK(gen(&cfg, &normal, evbuf, wbuf) == 0, "F1 generate ok");
    CHECK(normal.n_msgs == 900u * 6u + (900u * 6u) / 8u, "F1 msgs == 6075");
    CHECK(normal.n_events == 2u * normal.n_msgs + 139u,
          "F1 events == 12289");

    /* F2/F3: フラッド生成（900件） */
    seqgen_default_cfg(&cfg);
    cfg.flood = 1;
    CHECK(gen(&cfg, &flood, evbuf2, wbuf2) == 0, "F2 generate ok");
    CHECK(flood.n_msgs == normal.n_msgs, "F2 msgs identical");
    CHECK(flood.n_words == normal.n_words, "F2 words identical");
    CHECK(memcmp(wbuf, wbuf2, normal.n_words * sizeof(uint16_t)) == 0,
          "F2 word stream identical");
    {
        int ok = 1;
        uint32_t seen = 0;
        for (uint32_t i = 0; i < flood.descs[0].n_events; i++) {
            const ev_t * p = &evbuf2[i];
            if (p->action == EV_PRESENT) {
                if (p->time != (uint64_t)seen * 50u) ok = 0;
                seen++;
            }
        }
        CHECK(ok && seen == flood.n_msgs, "F3 present times are 0,50,100,... us");
    }

    /* F4: 250機・一様・フラッド */
    seqgen_default_cfg(&cfg);
    cfg.n_targets = 250; cfg.dist = SEQGEN_UNIFORM; cfg.flood = 1;
    CHECK(gen(&cfg, &flood, evbuf2, wbuf2) == 0, "F4 generate ok");
    CHECK(flood.n_msgs == 250u * cfg.replies_per
                        + (250u * cfg.replies_per) / 8u,
          "F4 msgs for 250 targets");
    {
        const ev_t * p = &evbuf2[0];
        CHECK(p->action == EV_PRESENT && p->time == 0, "F4 first present at 0");
    }

    /* F5: 周期変更 */
    seqgen_default_cfg(&cfg);
    cfg.n_targets = 10; cfg.dist = SEQGEN_UNIFORM;
    cfg.flood = 1; cfg.flood_cycle_us = 100;
    CHECK(gen(&cfg, &flood, evbuf2, wbuf2) == 0, "F5 generate ok");
    {
        int ok = 1; uint32_t seen = 0;
        for (uint32_t i = 0; i < flood.descs[0].n_events; i++) {
            const ev_t * p = &evbuf2[i];
            if (p->action == EV_PRESENT) {
                if (p->time != (uint64_t)seen * 100u) ok = 0;
                seen++;
            }
        }
        CHECK(ok && seen > 0, "F5 present times step by 100 us");
    }

    printf("seqgen flood: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
