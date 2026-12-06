/*
 * recv_core.c -- 対抗側（RA8P）検証コアの実装（ハード非依存）
 *
 * 仕様の正本：parameters.md（P-02/P-28/P-31/P-32）、
 * メッセージ形式：packet-definition.md（仮定義 v0.1）。
 * パッキングの組み立て／分解は共有ヘッダ busmock_params.h の
 * busmock_unpack_kind / busmock_unpack_seq を使う。
 *
 * TODO（未確認事項）：
 *   - D2は「送信カウンタ上位＋送信モード」と定義されているが、モード
 *     ビットの配分は未確認。暫定ではD2全ビットをカウンタ上位として
 *     照合する。案B（KIND_FORMAT_BYTE）ではD1の上位ニブルが通し番号と
 *     共有されるため、カウンタ照合ではD1を 0x0FFF でマスクする。
 *     実物の詰め方が判明したら packet-definition.md ごと差し替える。
 */

#include "recv_core.h"

#include <string.h>
#include <stdio.h>
#include <stdarg.h>

/* ------------------------------------------------------------------ */
/* 内部ヘルパ                                                          */
/* ------------------------------------------------------------------ */

/* 種別コード → スロット番号。未設定（0）や未知のコードは -1。 */
static int rx_slot_of(const rx_core_t * core, uint8_t kind)
{
    uint32_t i;
    for (i = 0u; i < RX_KIND_SLOTS; i++)
    {
        uint8_t code = core->st.kind[i].code;
        if ((code != 0u) && (code == kind))
        {
            return (int) i;
        }
    }
    return -1;
}

/* params から種別スロットのコードを解決する */
static void rx_resolve_kind_codes(rx_core_t * core)
{
    core->st.kind[RX_KIND_SLOT_REPLY].code   = (uint8_t) BUSMOCK_KIND_REPLY;
    core->st.kind[RX_KIND_SLOT_SWEEP].code   = (uint8_t) BUSMOCK_KIND_SWEEP;
    core->st.kind[RX_KIND_SLOT_DISPLAY].code = (uint8_t) (core->params.kind_display & 0xFFu);
    core->st.kind[RX_KIND_SLOT_ALARM].code   = (uint8_t) (core->params.kind_alarm & 0xFFu);
}

/* 最初の異常だけを記録する */
static void rx_note_first_error(rx_core_t * core, const char * fmt, ...)
{
    va_list ap;
    if (core->st.has_first_error)
    {
        return;
    }
    core->st.has_first_error = true;
    va_start(ap, fmt);
    (void) vsnprintf(core->st.first_error, sizeof core->st.first_error, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* 初期化／パラメータ                                                  */
/* ------------------------------------------------------------------ */

void rx_core_init(rx_core_t * core, const busmock_params_t * params, uint32_t vflags)
{
    memset(core, 0, sizeof *core);
    core->vflags = vflags;
    rx_core_set_params(core, params);
}

void rx_core_set_params(rx_core_t * core, const busmock_params_t * params)
{
    core->params = *params;
    /* ヘッダ部が7語以上になる設定はあり得ないので丸める（データ部最低1語） */
    if (core->params.hdr_words >= BUSMOCK_MSG_WORDS)
    {
        core->params.hdr_words = BUSMOCK_MSG_WORDS - 1u;
    }
    rx_resolve_kind_codes(core);
    core->win_len = 0u; /* パラメータ変更時は組立をリセットする */
}

/* ------------------------------------------------------------------ */
/* 組立器：語列 → 7語メッセージ                                        */
/* ------------------------------------------------------------------ */

bool rx_asm_feed_word(rx_core_t * core, uint16_t word, uint16_t msg_out[BUSMOCK_MSG_WORDS])
{
    busmock_kind_format_t fmt = (busmock_kind_format_t) core->params.kind_format;
    uint32_t hdr = core->params.hdr_words;

    if (core->win_len >= BUSMOCK_MSG_WORDS)
    {
        core->win_len = 0u; /* 安全側：通常は完成時点で0に戻っている */
    }
    core->win[core->win_len++] = word;

    /* D0（データ部先頭）がそろった時点で種別を検査する。
     * 既知の種別でなければ先頭の1語を捨てて組み直す（再同期）。
     * これにより、相手がすでに送出中のタイミングで受信を始めても
     * 最大で数語のうちにメッセージ境界へ合う。 */
    while (core->win_len > hdr)
    {
        uint8_t kind = busmock_unpack_kind(fmt, core->win[hdr]);
        if (rx_slot_of(core, kind) >= 0)
        {
            break;
        }
        memmove(&core->win[0], &core->win[1],
                (size_t) (core->win_len - 1u) * sizeof core->win[0]);
        core->win_len--;
        core->st.resync_drops++;
    }

    if (core->win_len >= BUSMOCK_MSG_WORDS)
    {
        memcpy(msg_out, core->win, sizeof core->win);
        core->win_len = 0u;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* 照合：通し番号（種別ごと）と送信カウンタ（全体）                    */
/* ------------------------------------------------------------------ */

static void rx_check_seq(rx_core_t * core, int slot, uint16_t seq)
{
    rx_kind_stats_t * ks = &core->st.kind[slot];

    ks->received++;
    if (!ks->synced)
    {
        ks->synced   = true;
        ks->last_seq = seq;
        return;
    }

    {
        uint16_t expected = (uint16_t) ((ks->last_seq + 1u) & BUSMOCK_SEQ_MASK);
        uint16_t diff     = (uint16_t) ((seq - expected) & BUSMOCK_SEQ_MASK);
        if (diff == 0u)
        {
            ks->last_seq = seq;
        }
        else if (diff <= 0x7FFu)
        {
            /* 前方への飛び：diff 件が欠落したとみなす */
            ks->lost    += diff;
            ks->last_seq = seq;
            rx_note_first_error(core, "seq kind=0x%X exp=%u got=%u",
                                (unsigned) ks->code, (unsigned) expected, (unsigned) seq);
        }
        else
        {
            /* 逆行：重複か順序入れ替わり。last_seq は動かさない */
            ks->dup_ooo++;
            rx_note_first_error(core, "seq-back kind=0x%X last=%u got=%u",
                                (unsigned) ks->code, (unsigned) ks->last_seq, (unsigned) seq);
        }
    }
}

static void rx_check_counter(rx_core_t * core, const uint16_t * d)
{
    busmock_kind_format_t fmt = (busmock_kind_format_t) core->params.kind_format;
    uint32_t lo = (uint32_t) d[1];
    uint32_t ctr;

    if (fmt == BUSMOCK_KIND_FORMAT_BYTE)
    {
        lo &= 0x0FFFu; /* 案B：D1上位ニブルは通し番号と共有（暫定処理） */
    }
    ctr = lo | ((uint32_t) d[2] << 16);

    if (!core->st.ctr_synced)
    {
        core->st.ctr_synced  = true;
        core->ctr_expected   = ctr + 1u;
        return;
    }

    {
        uint32_t expected = core->ctr_expected;
        uint32_t diff     = ctr - expected; /* uint32のラップ込み */
        if (diff == 0u)
        {
            core->ctr_expected = ctr + 1u;
        }
        else if (diff < 0x80000000u)
        {
            core->st.ctr_lost += diff;
            core->ctr_expected = ctr + 1u;
            rx_note_first_error(core, "ctr exp=%lu got=%lu",
                                (unsigned long) expected, (unsigned long) ctr);
        }
        else
        {
            core->st.ctr_dup_ooo++;
            rx_note_first_error(core, "ctr-back exp=%lu got=%lu",
                                (unsigned long) expected, (unsigned long) ctr);
        }
    }
}

/* テンプレート方式の照合：通し番号とカウンタはブロック局所値で、
 * 全体列としての連続性は定義されない（シナリオが構成的に定義
 * されるため）。代わりに、件数の集計と、語パターンの整合
 * （D1/D2 = tx、D3..D6 = tx+1..+4）を見る。パターン整合は
 * 供給側の ID 書き替えの破損を直接検出する。 */
static void rx_check_template(rx_core_t * core, int slot,
                              const uint16_t * d)
{
    busmock_kind_format_t fmt = (busmock_kind_format_t) core->params.kind_format;
    core->st.kind[slot].received++;

    uint32_t lo = (uint32_t) d[1];
    if (fmt == BUSMOCK_KIND_FORMAT_BYTE) lo &= 0x0FFFu;
    uint32_t tx = lo | ((uint32_t) d[2] << 16);
    uint32_t n_data = BUSMOCK_MSG_WORDS - core->params.hdr_words;
    for (uint32_t j = 3; j < n_data && j <= 6u; j++)
    {
        if (d[j] != (uint16_t) (tx + (j - 2u)))
        {
            core->st.pattern_errors++;
            rx_note_first_error(core, "pattern tx=%lu w%lu=%u",
                                (unsigned long) tx, (unsigned long) j,
                                (unsigned) d[j]);
            return;
        }
    }
}

void rx_verify_message(rx_core_t * core, const uint16_t msg[BUSMOCK_MSG_WORDS])
{
    busmock_kind_format_t fmt = (busmock_kind_format_t) core->params.kind_format;
    const uint16_t * d = &msg[core->params.hdr_words]; /* データ部相対へ */
    uint8_t  kind = busmock_unpack_kind(fmt, d[0]);
    uint16_t seq  = busmock_unpack_seq(fmt, d[0], d[1]);
    int slot = rx_slot_of(core, kind);

    core->st.total_msgs++;
    if (slot < 0)
    {
        /* 組立器で既知種別のみ通しているので通常は到達しない。保険。 */
        rx_note_first_error(core, "unknown kind=0x%X", (unsigned) kind);
        return;
    }

    if ((core->vflags & RX_VFLAG_TEMPLATE_STREAM) != 0u)
    {
        rx_check_template(core, slot, d);
        return;
    }

    rx_check_seq(core, slot, seq);

    if ((core->vflags & RX_VFLAG_COUNTER_CHECK) != 0u)
    {
        rx_check_counter(core, d);
    }
}

/* ------------------------------------------------------------------ */
/* ヘルスチェック統計                                                  */
/* ------------------------------------------------------------------ */

void rx_hc_record(rx_core_t * core, bool responded, uint32_t latency_us, uint32_t deadline_us)
{
    core->st.hc_requests++;
    if (!responded)
    {
        core->st.hc_timeouts++;
        core->st.hc_over_deadline++; /* タイムアウトは期限超過として数える */
        rx_note_first_error(core, "hc timeout");
        return;
    }
    core->st.hc_responses++;
    core->st.hc_last_us  = latency_us;
    core->st.hc_sum_us  += latency_us;
    if (latency_us > core->st.hc_max_us)
    {
        core->st.hc_max_us = latency_us;
    }
    if (latency_us > deadline_us)
    {
        core->st.hc_over_deadline++;
        rx_note_first_error(core, "hc over %lu us", (unsigned long) latency_us);
    }
}

/* ------------------------------------------------------------------ */
/* スナップショットと報告整形                                          */
/* ------------------------------------------------------------------ */

void rx_stats_snapshot(const rx_core_t * core, rx_stats_t * out)
{
    *out = core->st;
}

static int rx_appf(char * buf, size_t buf_len, int off, const char * fmt, ...)
{
    va_list ap;
    int n;
    if ((off < 0) || ((size_t) off >= buf_len))
    {
        return off;
    }
    va_start(ap, fmt);
    n = vsnprintf(&buf[off], buf_len - (size_t) off, fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        return off;
    }
    if ((size_t) n >= buf_len - (size_t) off)
    {
        return (int) buf_len - 1; /* 切り捨て：終端の '\0' 位置を返す */
    }
    return off + n;
}

int rx_format_report(const rx_stats_t * st, char * buf, size_t buf_len)
{
    const rx_kind_stats_t * rp = &st->kind[RX_KIND_SLOT_REPLY];
    const rx_kind_stats_t * sw = &st->kind[RX_KIND_SLOT_SWEEP];
    const rx_kind_stats_t * dp = &st->kind[RX_KIND_SLOT_DISPLAY];
    const rx_kind_stats_t * al = &st->kind[RX_KIND_SLOT_ALARM];
    uint32_t hc_avg = (st->hc_responses != 0u)
                      ? (uint32_t) (st->hc_sum_us / st->hc_responses) : 0u;
    int off = 0;

    off = rx_appf(buf, buf_len, off,
                  "[RX] msgs=%llu words=%llu resync=%lu ctr_lost=%llu ctr_dup=%lu pat_err=%lu\r\n",
                  (unsigned long long) st->total_msgs,
                  (unsigned long long) st->words_read,
                  (unsigned long) st->resync_drops,
                  (unsigned long long) st->ctr_lost,
                  (unsigned long) st->ctr_dup_ooo,
                  (unsigned long) st->pattern_errors);
    off = rx_appf(buf, buf_len, off,
                  "[RX] reply rx=%lu lost=%lu dup=%lu | sweep rx=%lu lost=%lu dup=%lu"
                  " | disp rx=%lu lost=%lu | alarm rx=%lu lost=%lu\r\n",
                  (unsigned long) rp->received, (unsigned long) rp->lost,
                  (unsigned long) rp->dup_ooo,
                  (unsigned long) sw->received, (unsigned long) sw->lost,
                  (unsigned long) sw->dup_ooo,
                  (unsigned long) dp->received, (unsigned long) dp->lost,
                  (unsigned long) al->received, (unsigned long) al->lost);
    off = rx_appf(buf, buf_len, off,
                  "[RX] hc req=%lu resp=%lu to=%lu over=%lu max_us=%lu last_us=%lu avg_us=%lu"
                  " | sector=%lu irq2=%lu\r\n",
                  (unsigned long) st->hc_requests, (unsigned long) st->hc_responses,
                  (unsigned long) st->hc_timeouts, (unsigned long) st->hc_over_deadline,
                  (unsigned long) st->hc_max_us, (unsigned long) st->hc_last_us,
                  (unsigned long) hc_avg,
                  (unsigned long) st->sector_count,
                  (unsigned long) st->reply_irq_count);
    if (st->has_first_error)
    {
        off = rx_appf(buf, buf_len, off, "[RX] first: %s\r\n", st->first_error);
    }
    return off;
}
