/*
 * test_app_session.c - アプリ核のセッション規律の単体試験
 *
 * 確認項目（2026-11-13 レビューの条件）：
 *  1. セッションは最初の BEGIN の送信元で固定される
 *  2. 転送中の別 peer のフレームは状態不変で拒否され、
 *     本来の転送はそのまま確定・開始できる
 *  3. START 受理後の追加フレームは BUSY として拒否され、
 *     実行状態（started）は維持される
 *  4. 未確定の転送は失効でき、その後に新しい転送が
 *     残滓なく成立する。開始済みは失効できない
 *  5. セッション終了後は別 peer でも新規セッションが始まる
 *  6. STOP は CRC 検証を通ったものだけが受理される (A-5)。
 *     CRC の壊れた STOP では実行は止まらない
 *
 * フレーム列は seqgen＋seq_sender で作り、メモリ上の
 * ストリームとして peer を付け替えて投入する。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ra8d_sim_app.h"
#include "../seq_sender.h"

static int fails;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); fails++; } \
} while (0)

/* フレーム列を集める sink */
static uint8_t stream[400000];
static uint32_t stream_len;
static int mem_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    memcpy(stream + stream_len, frame, len);
    stream_len += len;
    return 0;
}

/* ストリームから次のフレームを取り出す */
static uint32_t next_frame(const uint8_t * s, uint32_t len, uint32_t * off)
{
    if (*off >= len) return 0;
    uint32_t plen = seq_get_u16(s + *off + 3);
    uint32_t fl = plen + SEQ_FRAME_OVERHEAD;
    *off += fl;
    return fl;
}

static ev_t ev_buf[8000];
static uint16_t word_buf[40000];
static ra8d_sim_app_t app;

static void fresh_app(void)
{
    app_init(&app, ev_buf, 8000, word_buf, 40000);
}

/* ストリーム全体を peer で投入し、最後のイベントを返す */
static app_event_t feed_all(uint32_t peer, uint32_t upto)
{
    uint32_t off = 0, n = 0;
    app_event_t ev = APP_EV_NONE;
    while (off < stream_len && n < upto) {
        uint32_t save = off;
        uint32_t fl = next_frame(stream, stream_len, &off);
        if (fl == 0) break;
        ev = app_feed_from(&app, peer, stream + save, fl);
        n++;
    }
    return ev;
}

int main(void)
{
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    cfg.n_targets = 10;             /* 小さな転送で十分 */
    seqgen_out_t gen;
    memset(&gen, 0, sizeof(gen));
    gen.events_cap = 4096;
    gen.words_cap = 4096;
    gen.events = (ev_t *)malloc(sizeof(ev_t) * gen.events_cap);
    gen.words = (uint16_t *)malloc(sizeof(uint16_t) * gen.words_cap);
    if (seqgen_generate(&cfg, &gen) != 0) { printf("gen failed\n"); return 2; }
    stream_len = 0;
    if (seq_send_all(mem_sink, NULL, &gen, NULL, NULL) != 0) {
        printf("send failed\n");
        return 2;
    }
    const uint32_t PEER_A = 111, PEER_B = 222;

    /* 1+2: A の転送途中に B が割り込んでも A が成立する */
    fresh_app();
    {
        uint32_t off = 0;
        uint32_t fl = next_frame(stream, stream_len, &off);  /* BEGIN */
        CHECK(app_feed_from(&app, PEER_A, stream, fl) == APP_EV_NONE,
              "A BEGIN accepted");
        CHECK(app.session_active && app.session_peer == PEER_A,
              "session fixed to A at BEGIN");
        app_event_t evb = app_feed_from(&app, PEER_B, stream, fl);
        CHECK(evb == APP_EV_WRONG_PEER, "B BEGIN during A transfer -> WRONG_PEER");
        /* A の残りを投入して確定・開始まで進む */
        app_event_t ev = APP_EV_NONE;
        int committed = 0;
        while (off < stream_len) {
            uint32_t save = off;
            uint32_t l = next_frame(stream, stream_len, &off);
            ev = app_feed_from(&app, PEER_A, stream + save, l);
            if (ev == APP_EV_COMMITTED) committed = 1;
        }
        CHECK(committed, "A transfer commits despite B interference");
        CHECK(ev == APP_EV_STARTED, "A START accepted");
    }

    /* 3: 開始後の追加フレームは BUSY、実行状態は維持 */
    {
        app_event_t ev = app_feed_from(&app, PEER_A, stream, 10);
        CHECK(ev == APP_EV_BUSY, "frame after START -> BUSY");
        CHECK(app.started == 1, "run state preserved after BUSY frame");
        app_event_t ev2 = app_feed_from(&app, PEER_B, stream, 10);
        CHECK(ev2 == APP_EV_WRONG_PEER, "other peer after START -> WRONG_PEER");
        CHECK(app.started == 1, "run state preserved after wrong-peer frame");
    }

    /* 5: 終了後は別 peer で新規セッションが始まる */
    app_session_close(&app);
    CHECK(!app.session_active && !app.started, "session closed cleanly");
    {
        app_event_t ev = feed_all(PEER_B, 1u << 30);
        CHECK(ev == APP_EV_STARTED, "new session from B after close");
    }

    /* 4: 未確定は失効でき、残滓なく再転送できる。開始済みは不可 */
    app_session_close(&app);
    fresh_app();
    {
        uint32_t off = 0;
        uint32_t fl = next_frame(stream, stream_len, &off);  /* BEGIN のみ */
        (void)app_feed_from(&app, PEER_A, stream, fl);
        CHECK(app_expire_staging(&app) == 1, "uncommitted staging expires");
        CHECK(!app.session_active, "session cleared by expiry");
        app_event_t ev = feed_all(PEER_A, 1u << 30);
        CHECK(ev == APP_EV_STARTED, "fresh transfer after expiry succeeds");
        CHECK(app_expire_staging(&app) == 0, "started session cannot expire");
        CHECK(app.started == 1, "started session survives expiry attempt");
    }

    /* 6: STOP の CRC 検証 (A-5)。この時点で A の実行中セッションがある */
    {
        uint8_t stopf[SEQ_FRAME_OVERHEAD];
        uint32_t sl = seq_frame_build(stopf, sizeof(stopf),
                                      SEQ_TYPE_STOP, NULL, 0);
        CHECK(sl > 0, "STOP frame built");
        stopf[sl - 1] ^= 0xFF;   /* CRC を壊す */
        app_event_t ev = app_feed_from(&app, PEER_A, stopf, sl);
        CHECK(ev == APP_EV_REJECTED, "STOP with bad CRC -> REJECTED");
        CHECK(app.started == 1, "run state preserved after bad-CRC STOP");
        sl = seq_frame_build(stopf, sizeof(stopf), SEQ_TYPE_STOP, NULL, 0);
        ev = app_feed_from(&app, PEER_A, stopf, sl);
        CHECK(ev == APP_EV_STOPPED, "valid STOP -> STOPPED");
        CHECK(app.started == 0, "run state cleared by valid STOP");
    }

    free(gen.events);
    free(gen.words);
    printf("test_app_session: %s (%d failures)\n",
           fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
