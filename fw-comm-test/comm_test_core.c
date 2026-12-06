/*
 * comm_test_core.c -- 通信テスト ハード非依存部の実装
 * フレーム整形と統計リセットのみ。FSP／FreeRTOSには触らない。
 */

#include "comm_test_core.h"

#include <string.h>

/* ---- little-endian の明示読み書き（ホストでも基板でも同じ結果） ---- */

static void put_u16le(uint8_t * p, uint16_t v)
{
    p[0] = (uint8_t) (v & 0xFFu);
    p[1] = (uint8_t) ((v >> 8) & 0xFFu);
}

static void put_u32le(uint8_t * p, uint32_t v)
{
    p[0] = (uint8_t) (v & 0xFFu);
    p[1] = (uint8_t) ((v >> 8) & 0xFFu);
    p[2] = (uint8_t) ((v >> 16) & 0xFFu);
    p[3] = (uint8_t) ((v >> 24) & 0xFFu);
}

static uint16_t get_u16le(const uint8_t * p)
{
    return (uint16_t) ((uint16_t) p[0] | ((uint16_t) p[1] << 8));
}

static uint32_t get_u32le(const uint8_t * p)
{
    return (uint32_t) p[0]
         | ((uint32_t) p[1] << 8)
         | ((uint32_t) p[2] << 16)
         | ((uint32_t) p[3] << 24);
}

/* ------------------------------------------------------------------ */

void comm_stats_reset(comm_stats_t * p_stats)
{
    memset(p_stats, 0, sizeof(*p_stats));
}

void comm_udp_build(uint32_t seq, const uint16_t words[BUSMOCK_MSG_WORDS],
                    comm_udp_frame_t * p_out)
{
    uint32_t i;

    put_u16le(&p_out->bytes[0], (uint16_t) COMM_TEST_UDP_MAGIC);
    put_u32le(&p_out->bytes[2], seq);
    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        put_u16le(&p_out->bytes[6u + (i * 2u)], words[i]);
    }
}

bool comm_udp_parse(const uint8_t * p_buf, size_t len,
                    uint32_t * p_seq_out,
                    uint16_t words_out[BUSMOCK_MSG_WORDS])
{
    uint32_t i;

    if ((p_buf == NULL) || (len < COMM_TEST_UDP_FRAME_LEN))
    {
        return false;
    }
    if (get_u16le(&p_buf[0]) != (uint16_t) COMM_TEST_UDP_MAGIC)
    {
        return false;
    }
    if (p_seq_out != NULL)
    {
        *p_seq_out = get_u32le(&p_buf[2]);
    }
    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        words_out[i] = get_u16le(&p_buf[6u + (i * 2u)]);
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* パケット定義（検証・切替・生成）                                    */
/* ------------------------------------------------------------------ */

void comm_pkt_def_defaults(pkt_def_t * p_def)
{
    p_def->msg_words       = (uint16_t) BUSMOCK_MSG_WORDS;
    p_def->kind_format     = (uint16_t) BUSMOCK_KIND_FORMAT_NIBBLE;
    p_def->kind_reply      = (uint16_t) BUSMOCK_KIND_REPLY;
    p_def->kind_sweep      = (uint16_t) BUSMOCK_KIND_SWEEP;
    p_def->sweep_interval  = (uint16_t) BUSMOCK_SWEEP_INTERVAL;
    p_def->hdr_words       = 0u; /* busmock_params の既定に同じ */
    p_def->payload_pattern = (uint16_t) COMM_PKT_PAYLOAD_INCREMENT;
}

bool comm_pkt_def_validate(const pkt_def_t * p_def)
{
    if (p_def == NULL)
    {
        return false;
    }
    /* 物理バッファ（comm_bus_msg_t = 7ワード）に収まる論理長であること。
     * データ部には最低 D0（種別＋通し番号）が要る。 */
    if ((p_def->msg_words < 1u) ||
        (p_def->msg_words > (uint16_t) BUSMOCK_MSG_WORDS))
    {
        return false;
    }
    if (p_def->hdr_words >= p_def->msg_words)
    {
        return false;
    }
    if (p_def->kind_format > (uint16_t) BUSMOCK_KIND_FORMAT_BYTE)
    {
        return false;
    }
    /* 種別コードはニブル（案A）でもバイト（案B）でも 1 バイトに収まる値 */
    if ((p_def->kind_reply > 0xFFu) || (p_def->kind_sweep > 0xFFu))
    {
        return false;
    }
    if (p_def->payload_pattern > (uint16_t) COMM_PKT_PAYLOAD_COUNTER)
    {
        return false;
    }
    /* sweep_interval は 0（スイープなし）を含め任意 */
    return true;
}

bool comm_pkt_def_parse(const uint8_t * p_buf, size_t len, pkt_def_t * p_out)
{
    pkt_def_t def;

    if ((p_buf == NULL) || (p_out == NULL) ||
        (len < (size_t) COMM_PKT_DEF_DGRAM_LEN))
    {
        return false;
    }
    if (get_u16le(&p_buf[0]) != (uint16_t) COMM_PKT_DEF_MAGIC)
    {
        return false;
    }
    if (get_u16le(&p_buf[2]) != (uint16_t) COMM_PKT_DEF_VERSION)
    {
        return false;
    }
    def.msg_words       = get_u16le(&p_buf[4]);
    def.kind_format     = get_u16le(&p_buf[6]);
    def.kind_reply      = get_u16le(&p_buf[8]);
    def.kind_sweep      = get_u16le(&p_buf[10]);
    def.sweep_interval  = get_u16le(&p_buf[12]);
    def.hdr_words       = get_u16le(&p_buf[14]);
    def.payload_pattern = get_u16le(&p_buf[16]);
    /* [18..23] reserved は見ない */
    if (!comm_pkt_def_validate(&def))
    {
        return false;
    }
    *p_out = def;
    return true;
}

void comm_pkt_gen_init(comm_pkt_gen_t * p_gen)
{
    memset(p_gen, 0, sizeof(*p_gen));
    comm_pkt_def_defaults(&p_gen->active);
    p_gen->pending_valid = false;
}

bool comm_pkt_def_offer(comm_pkt_gen_t * p_gen, const pkt_def_t * p_def)
{
    if ((p_gen == NULL) || !comm_pkt_def_validate(p_def))
    {
        if (p_gen != NULL)
        {
            p_gen->def_rejected++;
        }
        return false;
    }
    p_gen->pending = *p_def;
    p_gen->pending_valid = true;
    p_gen->def_accepted++;
    return true;
}

uint32_t comm_pkt_build_next(comm_pkt_gen_t * p_gen,
                             uint16_t words_out[BUSMOCK_MSG_WORDS])
{
    pkt_def_t * p_def;
    uint32_t    i;
    uint32_t    hdr;
    uint32_t    data_words;
    uint16_t    kind;
    uint16_t    seq;
    bool        is_sweep;

    /* --- メッセージ境界：pending があれば、ここでだけ切り替える --- */
    if (p_gen->pending_valid)
    {
        p_gen->active = p_gen->pending;
        p_gen->pending_valid = false;
        p_gen->def_switches++;
        p_gen->seq_reply = 0u;
        p_gen->seq_sweep = 0u;
        p_gen->replies_in_row = 0u;
        /* send_counter と incr_counter は切替を跨いで継続する */
    }
    p_def = &p_gen->active;
    hdr = (uint32_t) p_def->hdr_words;
    data_words = (uint32_t) p_def->msg_words - hdr;

    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        words_out[i] = 0u;
    }

    /* --- 種別決定：リプライを sweep_interval 通出したら次はスイープ --- */
    is_sweep = (p_def->sweep_interval > 0u) &&
               (p_gen->replies_in_row >= (uint32_t) p_def->sweep_interval);
    if (is_sweep)
    {
        kind = p_def->kind_sweep;
        seq = p_gen->seq_sweep;
        p_gen->seq_sweep =
            (uint16_t) ((p_gen->seq_sweep + 1u) & BUSMOCK_SEQ_MASK);
        p_gen->replies_in_row = 0u;
    }
    else
    {
        kind = p_def->kind_reply;
        seq = p_gen->seq_reply;
        p_gen->seq_reply =
            (uint16_t) ((p_gen->seq_reply + 1u) & BUSMOCK_SEQ_MASK);
        p_gen->replies_in_row++;
    }

    /* --- データ部 D0：種別＋通し番号 --- */
    words_out[hdr] = busmock_pack_d0((busmock_kind_format_t) p_def->kind_format,
                                     (uint8_t) kind, seq);

    /* --- データ部 D1：送信カウンタ下位（案Bでは上位ニブルを通し番号と共用） --- */
    if (data_words >= 2u)
    {
        if (p_def->kind_format == (uint16_t) BUSMOCK_KIND_FORMAT_BYTE)
        {
            words_out[hdr + 1u] = (uint16_t)
                (((uint32_t) (seq & 0x0Fu) << 12) |
                 (p_gen->send_counter & 0x0FFFu));
        }
        else
        {
            words_out[hdr + 1u] = (uint16_t) (p_gen->send_counter & 0xFFFFu);
        }
    }

    /* --- データ部 D2：送信カウンタ上位（テストではモード分は 0） --- */
    if (data_words >= 3u)
    {
        words_out[hdr + 2u] =
            (uint16_t) ((p_gen->send_counter >> 16) & 0xFFFFu);
    }

    /* --- 残り：ペイロード（payload_pattern） --- */
    for (i = hdr + 3u; i < (uint32_t) p_def->msg_words; i++)
    {
        if (p_def->payload_pattern == (uint16_t) COMM_PKT_PAYLOAD_FIXED)
        {
            words_out[i] = (uint16_t) COMM_PKT_FIXED_WORD;
        }
        else if (p_def->payload_pattern == (uint16_t) COMM_PKT_PAYLOAD_COUNTER)
        {
            words_out[i] = (uint16_t) (p_gen->send_counter & 0xFFFFu);
        }
        else /* COMM_PKT_PAYLOAD_INCREMENT */
        {
            words_out[i] = (uint16_t) (p_gen->incr_counter & 0xFFFFu);
            p_gen->incr_counter++;
        }
    }

    p_gen->send_counter++;
    return (uint32_t) p_def->msg_words;
}
