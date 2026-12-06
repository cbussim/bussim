/*
 * test_transfer.c - 段階1・2のホスト統合試験
 *
 * 生成（§6）→ v0.5 フレーム符号化 → 構築（検証つき）→
 * fw-engine 実行までを一貫して確認する。あわせて異常系
 * （破損・順序・容量・CRC32・切断・START照合）を注入し、
 * 安全停止と理由の区別を確認する。
 *
 * 回帰基準（fw-engine/test_scan_large.c の標準ケースA）：
 *   presents=3037 ok=3030 late=7 max_delay=264 underrun=0
 *   served=21259、4.000s で全完了。
 *   （2026-11-19：大セクタ幅を §6 定義の45°に訂正し基準を更新。
 *    旧基準 ok=3033 late=4 max_delay=244 は幅90°の誤配置による）
 *
 * シナリオの固定（2026-11-27）：本試験は転送・構築・実行の機構
 * 回帰であり、生成は1機あたり3回に固定する。6回（SPEC-189
 * §3.2）の全表シナリオはイベント 12,289 件で装置テーブル
 * 6,400 件を超えるため装置経路では成立せず、6回・900件の
 * 装置経路はテンプレート方式（template-compose 試験）が担う。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_run.h"
#include "seq_sender.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL: %s (line %d)\n", msg, __LINE__); } \
} while (0)

/* ---- メモリ sink ---- */
static uint8_t stream[4 * 1024 * 1024];
static uint32_t stream_len;
static int mem_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    if (stream_len + len > sizeof(stream)) return -1;
    memcpy(stream + stream_len, frame, len);
    stream_len += len;
    return 0;
}

/* ストリーム内の n 番目のフレームの位置と長さ */
static int frame_at(uint32_t n, uint32_t * off_out, uint32_t * len_out)
{
    uint32_t off = 0;
    for (uint32_t i = 0; ; i++) {
        uint8_t t; const uint8_t * p; uint32_t pl, cons;
        if (seq_frame_parse(stream + off, stream_len - off,
                            &t, &p, &pl, &cons) != SEQ_OK)
            return -1;
        if (i == n) { *off_out = off; *len_out = cons; return 0; }
        off += cons;
        if (off >= stream_len) return -1;
    }
}

static uint32_t count_frames(void)
{
    uint32_t off = 0, n = 0;
    while (off < stream_len) {
        uint8_t t; const uint8_t * p; uint32_t pl, cons;
        if (seq_frame_parse(stream + off, stream_len - off,
                            &t, &p, &pl, &cons) != SEQ_OK)
            break;
        off += cons;
        n++;
    }
    return n;
}

/* フレーム列を長さフィールドで歩いて構築器へ投入する
 * （破損フレームを含むストリームでも歩ける生の歩行）。
 * skip_frame 番目のフレームを飛ばし、drop_last>0 なら
 * 末尾のフレーム数を数えてその分を落とす代わりに、
 * 総フレーム数から引いた所で止める */
static tb_result_t feed_all(tb_t * tb, uint32_t skip_frame, int drop_last)
{
    uint32_t nf = count_frames();
    uint32_t off = 0, idx = 0;
    tb_result_t last = TB_OK;
    while (off + SEQ_FRAME_OVERHEAD <= stream_len) {
        uint32_t plen = seq_get_u16(stream + off + 3);
        if (plen > SEQ_MAX_PAYLOAD) return TB_ERR_FRAME;
        uint32_t flen = plen + SEQ_FRAME_OVERHEAD;
        if (off + flen > stream_len) break;
        if (idx != skip_frame &&
            !(drop_last && idx >= nf - (uint32_t)drop_last)) {
            last = tb_frame(tb, stream + off, flen);
            if (last != TB_OK && last != TB_COMMITTED) return last;
        }
        off += flen;
        idx++;
    }
    return last;
}

static seqgen_out_t gen;
static ev_t gen_events[8000];
static uint16_t gen_words[40000];
static ev_t rx_events[40000];
static uint16_t rx_words[300000];

static void make_stream(void)
{
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    cfg.replies_per = 3;   /* 機構回帰用に固定（冒頭注記参照） */
    memset(&gen, 0, sizeof(gen));
    gen.events = gen_events;
    gen.events_cap = 8000;
    gen.words = gen_words;
    gen.words_cap = 40000;
    if (seqgen_generate(&cfg, &gen) != 0) {
        printf("FAIL: seqgen\n");
        exit(2);
    }
    stream_len = 0;
    if (seq_send_all(mem_sink, NULL, &gen, NULL, NULL) != 0) {
        printf("FAIL: send\n");
        exit(2);
    }
}

int main(void)
{
    /* ---------- 1. CRC チェック値 ---------- */
    CHECK(seq_crc16((const uint8_t *)"123456789", 9) == 0x29B1u,
          "crc16 check value");
    CHECK(seq_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u,
          "crc32 check value");

    /* ---------- 2. レコード往復 ---------- */
    {
        ev_t in, out;
        memset(&in, 0, sizeof(in));
        in.ev_id = 123456; in.time_kind = TK_REL; in.action = EV_BRANCH;
        in.cond = COND_TIME_GE; in.prov = PROV_ESTIMATED;
        in.time = 0x1122334455667788ull; in.region = 5;
        in.offset = 70000; in.length = 42; in.generation = 9;
        in.target = 33; in.cond_val = 0xDEADBEEFCAFEull; in.aux = 77;
        in.src_ref = 999;
        uint8_t rec[SEQ_REC_SIZE];
        seq_rec_pack(&in, 7, rec);
        CHECK(rec[4] == 7, "rec carries seq_id");
        seq_rec_unpack(rec, &out);
        CHECK(out.ev_id == in.ev_id && out.time == in.time &&
              out.region == in.region && out.offset == in.offset &&
              out.length == in.length && out.target == in.target &&
              out.cond_val == in.cond_val && out.aux == in.aux &&
              out.src_ref == in.src_ref && out.prov == in.prov &&
              out.generation == 0,
              "rec roundtrip (generation is region-scoped)");
    }

    /* ---------- 3. 正常系：生成→転送→構築→一致 ---------- */
    make_stream();
    CHECK(gen.n_msgs == 3037 && gen.n_events == 6213 &&
          gen.n_words == 21259, "generator reproduces standard counts");
    static tb_t tb;
    tb_init(&tb, rx_events, 6400, rx_words, 262144);
    tb_result_t r = feed_all(&tb, UINT32_MAX, 0);
    CHECK(r == TB_OK, "golden stream accepted through START");
    CHECK(tb.state == TB_ST_COMMITTED, "table committed");
    CHECK(tb.ev_received == 6213 && tb.words_received == 21259,
          "received totals");
    {
        int same = 1;
        for (uint32_t i = 0; i < gen.n_events; i++) {
            if (memcmp(&gen.events[i], &rx_events[i], sizeof(ev_t)) != 0) {
                same = 0;
                printf("  first event mismatch at %u\n", i);
                break;
            }
        }
        CHECK(same, "rebuilt events identical to generated");
        CHECK(memcmp(gen.words, rx_words,
                     gen.n_words * sizeof(uint16_t)) == 0,
              "rebuilt words identical to generated");
    }

    /* ---------- 4. 正常系：実行→回帰基準 ---------- */
    {
        static seq_runner_t runner;
        int rc = seq_runner_exec(&runner, &tb, 0.14, 6000000);
        CHECK(rc == 0, "runner exec");
        const seq_run_metrics_t * m = &runner.m;
        printf("golden run: presents=%u ok=%u late=%u max_delay=%lld "
               "underrun=%u served=%llu done=%d end_t=%llu\n",
               m->presents, m->ok, m->late, (long long)m->max_delay,
               m->underrun, (unsigned long long)m->served, m->all_done,
               (unsigned long long)m->end_t);
        CHECK(m->presents == 3037 && m->ok == 3030 && m->late == 7 &&
              m->max_delay == 264 && m->underrun == 0 &&
              m->served == 21259 && m->all_done,
              "metrics equal large-scan case-A baseline");
        CHECK(m->validate_errors == 0, "engine validate clean");

        /* EXECLOG 往復（先頭エントリ） */
        const exec_log_t * l0 = engine_log(runner.eng, 0);
        uint8_t lrec[SEQ_LOGREC_SIZE];
        seq_logrec_pack(l0, lrec);
        exec_log_t back;
        seq_logrec_unpack(lrec, &back);
        CHECK(back.ev_id == l0->ev_id && back.scheduled == l0->scheduled &&
              back.executed == l0->executed && back.delay == l0->delay &&
              back.result == l0->result && back.src_ref == l0->src_ref,
              "execlog record roundtrip");
    }

    /* ---------- 5. 異常系 ---------- */
    /* 5a. DATA ペイロード破損（CRC16 で検出） */
    {
        uint32_t off, len;
        frame_at(3, &off, &len);         /* DATA フレーム */
        stream[off + 10] ^= 0xFFu;
        static tb_t t2;
        tb_init(&t2, rx_events, 6400, rx_words, 262144);
        tb_result_t rr = feed_all(&t2, UINT32_MAX, 0);
        CHECK(rr == TB_ERR_FRAME && t2.state == TB_ST_ERROR,
              "corrupted frame rejected (CRC16)");
        make_stream();   /* ストリームを復元 */
    }
    /* 5b. 表 CRC32 不一致（BEGIN の宣言を書き換え、CRC16 は付け直す） */
    {
        uint32_t off, len;
        frame_at(0, &off, &len);         /* BEGIN */
        /* ペイロード: sub1 + … table_crc32 はペイロード先頭+13 */
        stream[off + 5 + 13] ^= 0x01u;
        uint16_t crc = seq_crc16(stream + off + 2, len - 4);
        seq_put_u16(stream + off + len - 2, crc);
        static tb_t t3;
        tb_init(&t3, rx_events, 6400, rx_words, 262144);
        tb_result_t rr = feed_all(&t3, UINT32_MAX, 0);
        CHECK(rr == TB_ERR_TABLECRC, "table CRC32 mismatch rejected at END");
        make_stream();
    }
    /* 5c. BEGIN の前に DATA */
    {
        static tb_t t4;
        tb_init(&t4, rx_events, 6400, rx_words, 262144);
        uint32_t off, len;
        frame_at(1, &off, &len);         /* 最初の DATA */
        tb_result_t rr = tb_frame(&t4, stream + off, len);
        CHECK(rr == TB_ERR_STATE, "DATA before BEGIN rejected");
    }
    /* 5d. DATA の欠落（順序） */
    {
        static tb_t t5;
        tb_init(&t5, rx_events, 6400, rx_words, 262144);
        tb_result_t rr = feed_all(&t5, 2, 0);   /* DATA 1枚を飛ばす */
        CHECK(rr == TB_ERR_ORDER, "missing DATA frame rejected (order)");
    }
    /* 5e. 容量超過（36,139件宣言 vs 上限 6,400） */
    {
        seq_begin_t b;
        memset(&b, 0, sizeof(b));
        b.total_events = 36139;
        b.total_words = 252000;
        b.n_seqs = 1;
        b.n_regions = 1;
        b.descs[0].seq_id = 1;
        b.descs[0].n_events = 36139;
        b.regions[0].region_id = 0;
        b.regions[0].capacity_words = 252000;
        b.regions[0].generation = 1;
        static uint8_t pl[SEQ_MAX_PAYLOAD];
        static uint8_t fr[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
        uint32_t pln = seq_begin_encode(&b, pl, sizeof(pl));
        uint32_t fln = seq_frame_build(fr, sizeof(fr), SEQ_TYPE_SEQ, pl, pln);
        static tb_t t6;
        tb_init(&t6, rx_events, 6400, rx_words, 262144);
        tb_result_t rr = tb_frame(&t6, fr, fln);
        CHECK(rr == TB_ERR_CAPACITY, "oversize declaration rejected at BEGIN");
    }
    /* 5f. 切断（END なし）では確定しない */
    {
        static tb_t t7;
        tb_init(&t7, rx_events, 6400, rx_words, 262144);
        feed_all(&t7, UINT32_MAX, 2);    /* END と START を落とす */
        CHECK(t7.state == TB_ST_RECEIVING, "truncated stream never commits");
    }
    /* 5g. START の CRC 不一致 */
    {
        static tb_t t8;
        tb_init(&t8, rx_events, 6400, rx_words, 262144);
        uint32_t nf = count_frames();
        tb_result_t rr = TB_OK;
        for (uint32_t i = 0; i + 1 < nf; i++) {   /* START の手前まで */
            uint32_t off, len;
            frame_at(i, &off, &len);
            rr = tb_frame(&t8, stream + off, len);
            if (rr != TB_OK && rr != TB_COMMITTED) break;
        }
        CHECK(t8.state == TB_ST_COMMITTED, "pre-START state committed");
        static uint8_t pl[8];
        seq_put_u32(pl, 0xDEADBEEFu);
        seq_put_u32(pl + 4, 0);
        static uint8_t fr[64];
        uint32_t fln = seq_frame_build(fr, sizeof(fr), SEQ_TYPE_START, pl, 8);
        rr = tb_frame(&t8, fr, fln);
        CHECK(rr == TB_ERR_STARTCRC, "START with wrong CRC rejected");
    }

    printf("test_transfer: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
