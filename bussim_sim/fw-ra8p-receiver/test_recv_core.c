/*
 * test_recv_core.c -- recv_core（対抗側検証コア）のホスト試験
 *
 * 2026-11-27 追加。recv_core.c はこれまで gcc -fsyntax-only の確認のみで
 * 振る舞いの試験が無かった。本試験は組立器（再同期を含む）、種別ごとの
 * 通し番号照合、D1/D2 送信カウンタ照合、ヘルスチェック統計、報告整形を
 * ホストで確認する。メッセージ形式は packet-definition 仮定義 v0.1（案A）:
 *   D0 = 種別ニブル<<12 | 12ビット通し番号、D1/D2 = 送信カウンタ下位/上位、
 *   D3..D6 = カウンタ+1..+4（送信側 seqgen のパターンに合わせる）。
 *
 * ビルド: gcc -I. -Ifw-ra8p-receiver fw-ra8p-receiver/recv_core.c \
 *             fw-ra8p-receiver/test_recv_core.c -o test_recv_core
 */
#include <stdio.h>
#include <string.h>

#include "busmock_params.h"
#include "recv_core.h"

static int s_failures = 0;
static int s_checks   = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        s_checks++;                                                     \
        if (!(cond)) {                                                  \
            s_failures++;                                               \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                               \
    } while (0)

/* 1メッセージ分を組む（案A） */
static void make_msg(uint16_t msg[BUSMOCK_MSG_WORDS], uint8_t kind,
                     uint16_t seq, uint32_t ctr)
{
    msg[0] = (uint16_t) (((uint16_t) kind << 12) | (seq & 0x0FFFu));
    msg[1] = (uint16_t) (ctr & 0xFFFFu);
    msg[2] = (uint16_t) ((ctr >> 16) & 0xFFFFu);
    msg[3] = (uint16_t) ((ctr + 1u) & 0xFFFFu);
    msg[4] = (uint16_t) ((ctr + 2u) & 0xFFFFu);
    msg[5] = (uint16_t) ((ctr + 3u) & 0xFFFFu);
    msg[6] = (uint16_t) ((ctr + 4u) & 0xFFFFu);
}

/* 語列を組立器へ流し、完成したメッセージをその場で照合へ回す */
static void feed_msg(rx_core_t * core, const uint16_t msg[BUSMOCK_MSG_WORDS])
{
    uint16_t out[BUSMOCK_MSG_WORDS];
    int i;
    for (i = 0; i < (int) BUSMOCK_MSG_WORDS; i++)
    {
        if (rx_asm_feed_word(core, msg[i], out))
        {
            rx_verify_message(core, out);
        }
    }
}

static void init_core(rx_core_t * core)
{
    busmock_params_t p;
    busmock_params_init_defaults(&p);
    rx_core_init(core, &p, RX_VFLAG_COUNTER_CHECK);
}

int main(void)
{
    /* 1. 正常系: リプライ10件、欠落なし */
    {
        rx_core_t core;
        rx_stats_t st;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        int i;
        init_core(&core);
        for (i = 0; i < 10; i++)
        {
            make_msg(msg, 0xC, (uint16_t) i, (uint32_t) (100 + i));
            feed_msg(&core, msg);
        }
        rx_stats_snapshot(&core, &st);
        CHECK(st.total_msgs == 10u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].received == 10u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].lost == 0u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].dup_ooo == 0u);
        CHECK(st.ctr_lost == 0u);
        CHECK(st.ctr_dup_ooo == 0u);
        CHECK(st.resync_drops == 0u);
    }

    /* 2. 通し番号の欠落: seq 3 を飛ばすと lost=1、カウンタは連続 */
    {
        rx_core_t core;
        rx_stats_t st;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        static const uint16_t seqs[4] = {0u, 1u, 2u, 4u};
        int i;
        init_core(&core);
        for (i = 0; i < 4; i++)
        {
            make_msg(msg, 0xC, seqs[i], (uint32_t) (200 + i));
            feed_msg(&core, msg);
        }
        rx_stats_snapshot(&core, &st);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].received == 4u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].lost == 1u);
        CHECK(st.ctr_lost == 0u);
        CHECK(st.has_first_error);
    }

    /* 3. カウンタの欠落: 期待 204 のところへ 210 が来ると ctr_lost=6 */
    {
        rx_core_t core;
        rx_stats_t st;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        int i;
        init_core(&core);
        for (i = 0; i < 4; i++)
        {
            make_msg(msg, 0xC, (uint16_t) i, (uint32_t) (200 + i));
            feed_msg(&core, msg);
        }
        make_msg(msg, 0xC, 4u, 210u);
        feed_msg(&core, msg);
        rx_stats_snapshot(&core, &st);
        CHECK(st.ctr_lost == 6u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].lost == 0u);
    }

    /* 4. 再同期: 未知の種別の語を3つ流してから正常メッセージ */
    {
        rx_core_t core;
        rx_stats_t st;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        uint16_t out[BUSMOCK_MSG_WORDS];
        init_core(&core);
        (void) rx_asm_feed_word(&core, 0x5000u, out);
        (void) rx_asm_feed_word(&core, 0x5001u, out);
        (void) rx_asm_feed_word(&core, 0x5002u, out);
        make_msg(msg, 0x8, 0u, 300u); /* スイープ */
        feed_msg(&core, msg);
        rx_stats_snapshot(&core, &st);
        CHECK(st.resync_drops == 3u);
        CHECK(st.total_msgs == 1u);
        CHECK(st.kind[RX_KIND_SLOT_SWEEP].received == 1u);
    }

    /* 5. ヘルスチェック統計: 正常1、期限超過1、タイムアウト1 */
    {
        rx_core_t core;
        rx_stats_t st;
        init_core(&core);
        rx_hc_record(&core, true, 50u, 100u);
        rx_hc_record(&core, true, 150u, 100u);
        rx_hc_record(&core, false, 0u, 100u);
        rx_stats_snapshot(&core, &st);
        CHECK(st.hc_requests == 3u);
        CHECK(st.hc_responses == 2u);
        CHECK(st.hc_timeouts == 1u);
        CHECK(st.hc_over_deadline == 2u);
        CHECK(st.hc_max_us == 150u);
    }

    /* 6. 報告整形: [RX] を含む文字列が出る */
    {
        rx_core_t core;
        rx_stats_t st;
        char buf[1024];
        int n;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        init_core(&core);
        make_msg(msg, 0xC, 0u, 1u);
        feed_msg(&core, msg);
        rx_stats_snapshot(&core, &st);
        n = rx_format_report(&st, buf, sizeof buf);
        CHECK(n > 0);
        CHECK(strstr(buf, "[RX]") != NULL);
    }

    /* 7. テンプレート方式：ブロック局所の通し番号・カウンタが
     * 混在しても連続性エラーにならず、語パターンの破損だけを
     * 検出する */
    {
        rx_core_t core;
        rx_stats_t st;
        busmock_params_t p;
        uint16_t msg[BUSMOCK_MSG_WORDS];
        busmock_params_init_defaults(&p);
        rx_core_init(&core, &p, RX_VFLAG_TEMPLATE_STREAM);
        /* ベース（tx 100000 台）と差分（tx 150000 台）が時刻順に
         * 混在する提示列を模す。通し番号はブロック局所値。 */
        make_msg(msg, 0xC, 5u, 100005u); feed_msg(&core, msg);
        make_msg(msg, 0xC, 2u, 150002u); feed_msg(&core, msg);
        make_msg(msg, 0xC, 6u, 100006u); feed_msg(&core, msg);
        make_msg(msg, 0x8, 0u, 100007u); feed_msg(&core, msg);
        rx_stats_snapshot(&core, &st);
        CHECK(st.total_msgs == 4u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].received == 3u);
        CHECK(st.kind[RX_KIND_SLOT_REPLY].lost == 0u);
        CHECK(st.ctr_lost == 0u && st.ctr_dup_ooo == 0u);
        CHECK(st.pattern_errors == 0u);
        CHECK(!st.has_first_error);
        /* パターンを 1 語壊すと検出される */
        make_msg(msg, 0xC, 7u, 100008u);
        msg[4] ^= 0x00FFu;
        feed_msg(&core, msg);
        rx_stats_snapshot(&core, &st);
        CHECK(st.pattern_errors == 1u);
        CHECK(st.has_first_error);
    }

    printf("test_recv_core: %d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0)
    {
        printf("test_recv_core: ALL PASS\n");
        return 0;
    }
    return 1;
}
