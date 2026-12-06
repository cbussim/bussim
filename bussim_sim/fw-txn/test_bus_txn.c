/*
 * test_bus_txn.c - 要求・応答トランザクション層のホスト試験
 *
 * 経路：書込み語列 → 組立 → 解釈 → 対応表検索 → 応答選択 →
 * エンジン動的提示 → 提示完了・実行記録、までを通す。
 * 応答内容の検証は応答バッファ（スロット）と提示履歴で行う
 * （ホストバックエンドは語内容を持たないため）。
 */
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <string.h>
#include "../fw-engine/engine.h"
#include "../fw-engine/backend_host.h"
#include "bus_txn.h"

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static host_backend_t hb;
static engine_t *eng;
static bus_txn_t txn;
static uint16_t resp_words[BUS_TXN_RESP_SLOTS * BUS_TXN_MAX_PKT_WORDS];

static const uint16_t PKT1[7] = { 0xC101, 0xAAAA, 1, 2, 3, 4, 5 };
static const uint16_t PKT2[7] = { 0xC202, 0xBBBB, 9, 8, 7, 6, 5 };

static void setup(void)
{
    host_backend_init(&hb, 64, 7.0 / 50.0);
    backend_t be = host_backend_iface(&hb);
    static ev_t evs[1];
    evs[0].ev_id = 1; evs[0].action = EV_END; evs[0].time_kind = TK_ABS;
    static seq_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.seq_id = 1; desc.events = evs; desc.n_events = 1;
    static region_desc_t regions[1];
    memset(regions, 0, sizeof(regions));
    regions[0].id = BUS_TXN_RESP_REGION;
    regions[0].capacity_words = BUS_TXN_RESP_SLOTS * BUS_TXN_MAX_PKT_WORDS;
    regions[0].loaded_words = regions[0].capacity_words;
    regions[0].generation = 1;
    regions[0].owner_seq = -1;
    eng = engine_create(&be, &desc, 1, NULL, 0, regions, 1);
    engine_set_timing(eng, 0, 0);
    engine_start(eng, 0);
    bus_txn_init(&txn);
    bus_txn_define_packet(&txn, 1, PKT1, 7);
    bus_txn_define_packet(&txn, 2, PKT2, 7);
    bus_txn_attach_engine(&txn, eng, resp_words, BUS_TXN_MAX_PKT_WORDS);
}

static void run_until_done(uint64_t max_adv)
{
    for (uint64_t t = 0; t < max_adv && !engine_all_done(eng); t += 100) {
        host_backend_advance(&hb, 100);
        engine_step(eng);
    }
}

static void feed_msg(uint16_t w0, uint16_t w1)
{
    uint64_t now = host_backend_now(&hb);
    uint16_t w[7] = { w0, w1, 0, 0, 0, 0, 0 };
    for (int i = 0; i < 7; i++) bus_txn_write_word(&txn, 0, w[i], now);
}

static volatile int t9_done;

/* T9 の生産者：200 メッセージをゆっくり push する */
void * t9_producer(void * arg)
{
    bus_txn_t * t = (bus_txn_t *) arg;
    for (int k = 0; k < 200; k++) {
        uint16_t m[7] = { (uint16_t) (0xA000 | (k & 0xFFF)), 0x0001,
                          0, 0, 0, 0, 0 };
        for (int i = 0; i < 7; i++) {
            while (!bus_txn_push_word(t, 0, m[i])) usleep(50);
            usleep(30);
        }
    }
    t9_done = 1;
    return NULL;
}

int main(void)
{
    printf("BusSim bus_txn host tests\n");
    bus_txn_stats_t st;

    /* T1: 一致する要求に応答パケット1が提示される */
    printf("== T1 matched request -> response present\n");
    int before = s_failed;
    setup();
    {
        bus_txn_rule_t rules[2] = {
            { 0xA, 0xFFFF, 0x0001, 1, 1000, 1 },
            { 0xA, 0xFFFF, 0x0002, 2, 500, 1 },
        };
        bus_txn_set_rules(&txn, rules, 2);
    }
    host_backend_advance(&hb, 10000);
    feed_msg(0xA005, 0x0001);
    bus_txn_stats(&txn, &st);
    CHECK(st.rx_total == 1 && st.matched == 1 && st.responded == 1,
          "rx/matched/responded = %u/%u/%u", st.rx_total, st.matched,
          st.responded);
    CHECK(memcmp(resp_words, PKT1, sizeof(PKT1)) == 0,
          "slot0 holds packet 1");
    CHECK(engine_resp_pending(eng) == 1, "response queued");
    run_until_done(100000);
    CHECK(engine_all_done(eng), "run completes incl. response");
    CHECK(hb.n_presents == 1 && hb.presents[0].region == BUS_TXN_RESP_REGION
          && hb.presents[0].length == 7,
          "response presented (region/len)");
    int resp_logged = 0;
    for (uint32_t i = 0; i < engine_log_count(eng); i++) {
        const exec_log_t * L = engine_log(eng, i);
        if (L->seq_id == 0xFF && L->action == EV_PRESENT) resp_logged = 1;
    }
    CHECK(resp_logged, "response present in engine log");
    printf("T1: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T2: 副指令が違えば別の応答が選ばれる */
    printf("== T2 different cmd -> different packet\n");
    before = s_failed;
    feed_msg(0xA006, 0x0002);
    CHECK(memcmp(resp_words + BUS_TXN_MAX_PKT_WORDS, PKT2,
                 sizeof(PKT2)) == 0, "slot1 holds packet 2");
    run_until_done(100000);
    CHECK(hb.n_presents == 2, "second response presented");
    printf("T2: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T3: 対応表を差し替えると同じ要求への応答が変わる */
    printf("== T3 rule replacement changes response\n");
    before = s_failed;
    {
        bus_txn_rule_t rules[1] = {
            { 0xA, 0xFFFF, 0x0001, 2, 100, 1 },
        };
        bus_txn_set_rules(&txn, rules, 1);
    }
    feed_msg(0xA007, 0x0001);
    bus_txn_stats(&txn, &st);
    CHECK(st.responded == 3, "third response queued");
    /* 3件目のスロット（slot 2）にパケット2が入る */
    CHECK(memcmp(resp_words + 2 * BUS_TXN_MAX_PKT_WORDS, PKT2,
                 sizeof(PKT2)) == 0, "slot2 now holds packet 2");
    run_until_done(100000);
    printf("T3: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T4: 一致しない書込みは記録のみで応答しない */
    printf("== T4 unmatched write is logged only\n");
    before = s_failed;
    uint32_t presents_before = (uint32_t) hb.n_presents;
    feed_msg(0xC009, 0x0001);   /* 種別 0xC は対応表に無い */
    bus_txn_stats(&txn, &st);
    CHECK(st.no_match == 1, "no_match counted");
    CHECK(engine_resp_pending(eng) == 0, "nothing queued");
    run_until_done(10000);
    CHECK((uint32_t) hb.n_presents == presents_before, "no new present");
    int nomatch_logged = 0;
    for (uint32_t i = 0; i < bus_txn_log_count(&txn); i++)
        if (bus_txn_log(&txn, i)->kind == TXN_LOG_NOMATCH) nomatch_logged = 1;
    CHECK(nomatch_logged, "NOMATCH in txn log");
    printf("T4: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T5: 案B の解釈でも一致する */
    printf("== T5 kind_format B\n");
    before = s_failed;
    txn.kind_format = 1;
    {
        bus_txn_rule_t rules[1] = {
            { 0xA0, 0x0FFF, 0x0003, 1, 100, 1 },
        };
        bus_txn_set_rules(&txn, rules, 1);
    }
    /* 案B：w0 上位バイト = 種別 0xA0、w1[11:0] = 副指令 3 */
    bus_txn_stats(&txn, &st);
    uint32_t matched_before = st.matched;
    feed_msg(0xA005, 0x0003);
    bus_txn_stats(&txn, &st);
    CHECK(st.matched == matched_before + 1,
          "format B matched (matched=%u)", st.matched);
    run_until_done(100000);
    printf("T5: %s\n", (s_failed == before) ? "PASS" : "FAIL");


    /* T6: FIFO 分離（push では処理されず、poll で処理される） */
    printf("== T6 FIFO separation\n");
    before = s_failed;
    setup();
    {
        bus_txn_rule_t rules[1] = {
            { 0xA, 0xFFFF, 0x0001, 1, 100, 1 },
        };
        bus_txn_set_rules(&txn, rules, 1);
    }
    for (int i = 0; i < 7; i++) {
        uint16_t w = (i == 0) ? 0xA001 : (i == 1) ? 0x0001 : 0;
        CHECK(bus_txn_push_word(&txn, 0, w) == 1, "push ok");
    }
    bus_txn_stats(&txn, &st);
    CHECK(st.rx_total == 0, "nothing processed before poll");
    CHECK(engine_resp_pending(eng) == 0, "no response before poll");
    uint32_t drained = bus_txn_poll(&txn, host_backend_now(&hb));
    CHECK(drained == 7, "poll drained 7 words (%u)", drained);
    bus_txn_stats(&txn, &st);
    CHECK(st.rx_total == 1 && st.responded == 1,
          "processed after poll");
    run_until_done(100000);
    printf("T6: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T7: FIFO 溢れは捨てた語数として識別できる */
    printf("== T7 FIFO overflow counted\n");
    before = s_failed;
    setup();
    int pushed = 0;
    for (int i = 0; i < BUS_TXN_FIFO_DEPTH + 10; i++)
        pushed += bus_txn_push_word(&txn, 0, 0x1234);
    /* SPSC リングは満杯判定のため1要素を空ける */
    CHECK(pushed == BUS_TXN_FIFO_DEPTH - 1, "fifo usable (%d)", pushed);
    bus_txn_stats(&txn, &st);
    CHECK(st.fifo_dropped == 11, "overflow counted (%u)",
          st.fifo_dropped);
    CHECK(st.loss_events == 1, "one loss episode (%u)", st.loss_events);
    printf("T7: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T8: パケット途中の欠落で誤応答せず、再同期後に復旧する */
    printf("== T8 loss mid-packet -> no wrong response, resync, recover\n");
    before = s_failed;
    setup();
    txn.resync_idle_counts = 1000;
    {
        bus_txn_rule_t rules[1] = {
            { 0xA, 0xFFFF, 0x0001, 1, 100, 1 },
        };
        bus_txn_set_rules(&txn, rules, 1);
    }
    host_backend_advance(&hb, 10000);
    /* 対応表に無い要求（副指令9）の先頭5語を入れる。
     * これがジャンクと組になっても応答は発生しない */
    bus_txn_push_word(&txn, 0, 0xA001);
    bus_txn_push_word(&txn, 0, 0x0009);
    bus_txn_push_word(&txn, 0, 0);
    bus_txn_push_word(&txn, 0, 0);
    bus_txn_push_word(&txn, 0, 0);
    /* FIFO をジャンクで満杯にする */
    while (bus_txn_push_word(&txn, 0, 0x0000)) { }
    /* 残り2語は欠落する */
    CHECK(bus_txn_push_word(&txn, 0, 0) == 0, "word 6 dropped");
    CHECK(bus_txn_push_word(&txn, 0, 0) == 0, "word 7 dropped");
    (void) bus_txn_poll(&txn, host_backend_now(&hb));
    /* 欠落印＋残り語＋次の正常メッセージ */
    bus_txn_push_word(&txn, 0, 0);
    bus_txn_push_word(&txn, 0, 0);
    {
        uint16_t m[7] = { 0xA002, 0x0001, 0, 0, 0, 0, 0 };
        for (int i = 0; i < 7; i++) bus_txn_push_word(&txn, 0, m[i]);
    }
    (void) bus_txn_poll(&txn, host_backend_now(&hb));
    bus_txn_stats(&txn, &st);
    CHECK(st.packets_discarded >= 1, "partial assembly invalidated (%u)",
          st.packets_discarded);
    CHECK(bus_txn_in_resync(&txn) == 1, "resync active");
    CHECK(st.resync_discarded >= 1, "resync discards counted (%u)",
          st.resync_discarded);
    CHECK(engine_resp_pending(eng) == 0 && st.responded == 0,
          "NO response from broken/misaligned data");
    /* 無受信が続けば再同期が終わる */
    (void) bus_txn_poll(&txn, host_backend_now(&hb) + 2000);
    CHECK(bus_txn_in_resync(&txn) == 0, "resync ended after idle");
    /* 復旧後は正常メッセージに応答する */
    {
        uint16_t m[7] = { 0xA003, 0x0001, 0, 0, 0, 0, 0 };
        for (int i = 0; i < 7; i++) bus_txn_push_word(&txn, 0, m[i]);
    }
    (void) bus_txn_poll(&txn, host_backend_now(&hb) + 2000);
    bus_txn_stats(&txn, &st);
    CHECK(st.responded == 1, "response after recovery");
    run_until_done(100000);
    CHECK(hb.n_presents >= 1, "recovered response presented");
    printf("T8: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T9: push（生産者スレッド）と poll（消費者）の並行実行 */
    printf("== T9 concurrent push/poll\n");
    before = s_failed;
    {
        static bus_txn_t t9;
        bus_txn_init(&t9);
        bus_txn_rule_t rules[1] = {
            { 0xA, 0xFFFF, 0x0001, 1, 0, 1 },
        };
        bus_txn_set_rules(&t9, rules, 1);
        bus_txn_define_packet(&t9, 1, PKT1, 7);
        /* エンジン未接続：一致件数だけを見る（FIFO の検証） */
        extern void * t9_producer(void *);
        pthread_t th;
        pthread_create(&th, NULL, t9_producer, &t9);
        uint64_t now = 0;
        /* 生産者が終わり、FIFO が空になるまで消費する
         * （空なら少し休み、生産者に CPU を譲る） */
        for (;;) {
            uint32_t n = bus_txn_poll(&t9, now++);
            if (n == 0) {
                if (t9_done) break;
                usleep(100);
            }
        }
        pthread_join(th, NULL);
        for (int i = 0; i < 10000; i++) (void) bus_txn_poll(&t9, now++);
        bus_txn_stats_t s9; bus_txn_stats(&t9, &s9);
        CHECK(s9.fifo_dropped == 0, "no drops under concurrency (%u)",
              s9.fifo_dropped);
        CHECK(s9.matched == 200, "all 200 messages matched (%u)",
              s9.matched);
        CHECK(s9.rx_total == 200, "all transactions assembled (%u)",
              s9.rx_total);
    }
    printf("T9: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T10: 要求1→要求2→応答1→応答2（対応関係の保持） */
    printf("== T10 interleaved requests keep pairing\n");
    before = s_failed;
    setup();
    {
        bus_txn_rule_t rules[2] = {
            { 0xA, 0xFFFF, 0x0001, 1, 2000, 1 },
            { 0xA, 0xFFFF, 0x0002, 2, 100, 1 },
        };
        bus_txn_set_rules(&txn, rules, 2);
    }
    host_backend_advance(&hb, 10000);
    feed_msg(0xA011, 0x0001);   /* 要求1：応答1、遅延は長い */
    feed_msg(0xA022, 0x0002);   /* 要求2：応答2、遅延は短い */
    CHECK(bus_txn_pending_count(&txn) == 2, "two pairs pending");
    {
        bus_txn_pending_t p0, p1;
        CHECK(bus_txn_pending_at(&txn, 0, &p0) == 0 &&
              p0.req_serial == 0x011 && p0.response_id == 1,
              "pair 1 = req 0x011 -> resp 1");
        CHECK(bus_txn_pending_at(&txn, 1, &p1) == 0 &&
              p1.req_serial == 0x022 && p1.response_id == 2,
              "pair 2 = req 0x022 -> resp 2");
    }
    CHECK(memcmp(resp_words, PKT1, sizeof(PKT1)) == 0 &&
          memcmp(resp_words + BUS_TXN_MAX_PKT_WORDS, PKT2,
                 sizeof(PKT2)) == 0, "both responses staged");
    run_until_done(200000);
    CHECK(hb.n_presents == 2 &&
          hb.presents[0].offset == 0 &&
          hb.presents[1].offset == BUS_TXN_MAX_PKT_WORDS,
          "responses presented in request order");
    (void) bus_txn_poll(&txn, host_backend_now(&hb));
    CHECK(bus_txn_pending_count(&txn) == 0, "pairs retired after logging");
    printf("T10: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* T11: A-1 回帰 — ペンディング表の回収漏れ（経路A・B） */
    before = s_failed;
    setup();
    {
        bus_txn_rule_t rule = { 0xA, 0xFFFF, 0x0001, 1, 1000, 1 };
        bus_txn_set_rules(&txn, &rule, 1);
    }
    /* 実行1: 3組を提示・回収させ、記録カーソルを前進させる */
    for (int k = 0; k < 3; k++) {
        host_backend_advance(&hb, 10000);
        feed_msg((uint16_t)(0xA010 + k), 0x0001);
        for (int i = 0; i < 60; i++) {
            host_backend_advance(&hb, 1000);
            engine_step(eng);
            (void) bus_txn_poll(&txn, host_backend_now(&hb));
        }
    }
    CHECK(bus_txn_pending_count(&txn) == 0, "T11 run1: all pairs retired");
    /* 経路B: engine_start で記録は 0 に戻る。カーソルが残ると
     * 次の応答の組は低い位置に記録され、回収されない */
    engine_start(eng, host_backend_now(&hb));
    host_backend_advance(&hb, 10000);
    feed_msg(0xA020, 0x0001);
    (void) bus_txn_poll(&txn, host_backend_now(&hb));
    CHECK(bus_txn_pending_count(&txn) == 1, "T11 run2: pair registered");
    for (int i = 0; i < 60; i++) {
        host_backend_advance(&hb, 1000);
        engine_step(eng);
        (void) bus_txn_poll(&txn, host_backend_now(&hb));
    }
    CHECK(bus_txn_pending_count(&txn) == 0,
          "T11 run2: pair retired despite log restart (A-1 path B)");
    /* 経路A: 応答がキューに残ったまま engine_stop で記録なしに
     * 破棄された組は、次のアタッチで消去される */
    {
        bus_txn_rule_t slow = { 0xA, 0xFFFF, 0x0001, 1, 100000000u, 1 };
        bus_txn_set_rules(&txn, &slow, 1);
    }
    host_backend_advance(&hb, 10000);
    feed_msg(0xA030, 0x0001);
    (void) bus_txn_poll(&txn, host_backend_now(&hb));
    CHECK(bus_txn_pending_count(&txn) == 1, "T11 stop: pair pending");
    engine_stop(eng);
    bus_txn_attach_engine(&txn, eng, resp_words, BUS_TXN_MAX_PKT_WORDS);
    CHECK(bus_txn_pending_count(&txn) == 0,
          "T11 stop: attach clears pairs discarded by engine_stop (A-1 path A)");
    printf("T11: %s\n", (s_failed == before) ? "PASS" : "FAIL");
    printf("== Summary: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
