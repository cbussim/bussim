/*
 * busmock_core.c - バスシミュレータ送信側コア（ハード非依存）
 *
 * protocol.md v0.3 のフレーム処理・パラメータ保持・供給進行管理。
 * 設計判断の記録：
 *   - 蓄積列は環状に供給する（末尾で先頭へ回る）。フラッド測定は
 *     有限長の代表列を繰り返し流す前提。served_msgs は回っても数え
 *     続けるので、停止条件1（総メッセージ数）はそのまま効く。
 *   - ペーシング（レート上限）はトークンバケット。IRQ2 の提示可否
 *     （busmock_core_word_available）で cadence を作る。マスタが
 *     IRQ を無視して読んでも供給自体は止めない（測定の実経路優先）。
 *   - 停止条件の成立で状態だけを READY に戻し、フレーム送信はしない。
 *     送信コールバックは net スレッド文脈（rx_bytes／poll）からのみ
 *     呼ばれる、という単一文脈の約束を守るため。
 *   - パラメータ一括（864バイト）の内部レイアウトは要確認（P-25）。
 *     仮置きとして「ID順に u32 little-endian を先頭から並べ、残りは
 *     ゼロ」を採る。TODO(P-25)
 */
#include "busmock_core.h"
#include "busmock_crc.h"
#include "busmock_params.h"

#include <stdio.h>
#include <string.h>

/* ---------------- 小物（エンディアン非依存の読み書き） ---------------- */

static uint32_t rd_u32le(const uint8_t * p)
{
    return ((uint32_t) p[0]) | ((uint32_t) p[1] << 8) |
           ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static void wr_u32le(uint8_t * p, uint32_t v)
{
    p[0] = (uint8_t) (v & 0xFFu);
    p[1] = (uint8_t) ((v >> 8) & 0xFFu);
    p[2] = (uint8_t) ((v >> 16) & 0xFFu);
    p[3] = (uint8_t) ((v >> 24) & 0xFFu);
}

/* ---------------- 状態 ---------------- */

static uint16_t * g_buf;              /* 蓄積バッファ（ボード層所有） */
static uint32_t   g_buf_words;        /* バッファ容量（語） */
static busmock_tx_fn_t g_tx;          /* フレーム送信コールバック */

static busmock_params_t g_params;     /* 現在のパラメータ */
static busmock_stats_t  g_stats;      /* 統計 */

static uint8_t  g_state = BUSMOCK_STATE_IDLE;
static uint32_t g_load_words;         /* LOAD中に受けた語数 */

/* START（v0.3）の保持分 */
static busmock_send_mode_t g_mode = BUSMOCK_MODE_FLOOD;
static uint32_t g_rate_msgs_per_sec;  /* 投入レート上限。0＝上限なし */
static uint8_t  g_stop_cond;          /* 0=STOPまで 1=総数 2=時間 3=スキャン */
static uint32_t g_stop_value;
static uint32_t g_seed;               /* 再実行可能性のため保持（ログにも出す） */
static uint32_t g_start_ms;           /* 供給開始時刻 */
static uint32_t g_last_poll_ms;       /* ペーシング補充の前回時刻 */
static uint32_t g_tokens_milli;       /* トークン残量（メッセージ×1000） */
static uint32_t g_word_pos;           /* 次に提示する語の位置 */
static uint32_t g_sectors_run;        /* 供給開始後のセクタ数 */

/* ---------------- フレーム送信 ---------------- */

static uint8_t g_tx_frame[5u + BUSMOCK_FRAME_MAX_PAYLOAD + 2u];

static void send_frame(uint8_t type, const uint8_t * p_payload, uint16_t length)
{
    if ((g_tx == NULL) || (length > BUSMOCK_FRAME_MAX_PAYLOAD))
    {
        return;
    }
    g_tx_frame[0] = 0xAAu;
    g_tx_frame[1] = 0x55u;
    g_tx_frame[2] = type;
    g_tx_frame[3] = (uint8_t) (length & 0xFFu);
    g_tx_frame[4] = (uint8_t) (length >> 8);
    if (length > 0u)
    {
        memcpy(&g_tx_frame[5], p_payload, length);
    }
    uint16_t crc = busmock_crc16_ccitt(&g_tx_frame[2], (uint32_t) (3u + length));
    g_tx_frame[5u + length]      = (uint8_t) (crc & 0xFFu);
    g_tx_frame[5u + length + 1u] = (uint8_t) (crc >> 8);
    g_tx((const uint8_t *) g_tx_frame, (uint32_t) (5u + length + 2u));
}

static void send_status(void)
{
    uint8_t pl[BUSMOCK_STATUS_PAYLOAD_LEN];

    pl[0] = g_state;
    wr_u32le(&pl[1],  g_stats.stored_msgs);
    wr_u32le(&pl[5],  g_stats.served_msgs);
    wr_u32le(&pl[9],  g_stats.bus_reads);
    wr_u32le(&pl[13], g_stats.errors);
    wr_u32le(&pl[17], g_stats.hc_requests);
    wr_u32le(&pl[21], g_stats.hc_late);
    wr_u32le(&pl[25], g_stats.sector_sent);
    pl[29] = (uint8_t) g_mode;
    send_frame(BUSMOCK_FT_STATUS, pl, (uint16_t) sizeof pl);
}

void busmock_core_send_log(const char * p_text)
{
    if (p_text == NULL)
    {
        return;
    }
    uint32_t n = (uint32_t) strlen(p_text);
    if (n > BUSMOCK_FRAME_MAX_PAYLOAD)
    {
        n = BUSMOCK_FRAME_MAX_PAYLOAD;
    }
    send_frame(BUSMOCK_FT_LOG, (const uint8_t *) p_text, (uint16_t) n);
}

/* ---------------- パラメータ ---------------- */

/* IDで1項目を書き換える。未知IDは false。 */
static bool param_apply_one(uint16_t id, uint32_t value)
{
    switch ((busmock_param_id_t) id)
    {
        case BUSMOCK_PARAM_HC_PERIOD_MS:      g_params.hc_period_ms      = value; break;
        case BUSMOCK_PARAM_IRQ0_POLARITY:     g_params.irq0_polarity     = value; break;
        case BUSMOCK_PARAM_IRQ2_POLARITY:     g_params.irq2_polarity     = value; break;
        case BUSMOCK_PARAM_SECTOR_PERIOD_CNT: g_params.sector_period_cnt = value; break;
        case BUSMOCK_PARAM_IRQ_PULSE_CNT:     g_params.irq_pulse_cnt     = value; break;
        case BUSMOCK_PARAM_RESP_DELAY_CNT:    g_params.resp_delay_cnt    = value; break;
        case BUSMOCK_PARAM_HDR_WORDS:         g_params.hdr_words         = value; break;
        case BUSMOCK_PARAM_KIND_FORMAT:       g_params.kind_format       = value; break;
        case BUSMOCK_PARAM_SWEEP_INTERVAL:    g_params.sweep_interval    = value; break;
        case BUSMOCK_PARAM_DISPLAY_PERIOD_MS: g_params.display_period_ms = value; break;
        case BUSMOCK_PARAM_ALARM_CYCLE_MS:    g_params.alarm_cycle_ms    = value; break;
        case BUSMOCK_PARAM_READ_ADDR:         g_params.read_addr         = value; break;
        case BUSMOCK_PARAM_KIND_DISPLAY:      g_params.kind_display      = value; break;
        case BUSMOCK_PARAM_KIND_ALARM:        g_params.kind_alarm        = value; break;
        default: return false;
    }
    return true;
}

static uint32_t param_read_one(uint16_t id, bool * p_ok)
{
    *p_ok = true;
    switch ((busmock_param_id_t) id)
    {
        case BUSMOCK_PARAM_HC_PERIOD_MS:      return g_params.hc_period_ms;
        case BUSMOCK_PARAM_IRQ0_POLARITY:     return g_params.irq0_polarity;
        case BUSMOCK_PARAM_IRQ2_POLARITY:     return g_params.irq2_polarity;
        case BUSMOCK_PARAM_SECTOR_PERIOD_CNT: return g_params.sector_period_cnt;
        case BUSMOCK_PARAM_IRQ_PULSE_CNT:     return g_params.irq_pulse_cnt;
        case BUSMOCK_PARAM_RESP_DELAY_CNT:    return g_params.resp_delay_cnt;
        case BUSMOCK_PARAM_HDR_WORDS:         return g_params.hdr_words;
        case BUSMOCK_PARAM_KIND_FORMAT:       return g_params.kind_format;
        case BUSMOCK_PARAM_SWEEP_INTERVAL:    return g_params.sweep_interval;
        case BUSMOCK_PARAM_DISPLAY_PERIOD_MS: return g_params.display_period_ms;
        case BUSMOCK_PARAM_ALARM_CYCLE_MS:    return g_params.alarm_cycle_ms;
        case BUSMOCK_PARAM_READ_ADDR:         return g_params.read_addr;
        case BUSMOCK_PARAM_KIND_DISPLAY:      return g_params.kind_display;
        case BUSMOCK_PARAM_KIND_ALARM:        return g_params.kind_alarm;
        default: *p_ok = false; return 0u;
    }
}

/* 一括ブロックの仮レイアウト（TODO(P-25)）：ID=1..14 を (ID-1)*4 の
 * オフセットに u32 LE で並べ、残りはゼロ。 */
static void param_all_serialize(uint8_t p_out[BUSMOCK_PARAM_ALL_SIZE])
{
    memset(p_out, 0, BUSMOCK_PARAM_ALL_SIZE);
    for (uint16_t id = 1u; id <= 14u; id++)
    {
        bool ok;
        uint32_t v = param_read_one(id, &ok);
        if (ok)
        {
            wr_u32le(&p_out[(id - 1u) * 4u], v);
        }
    }
}

static void param_all_parse(const uint8_t * p_block)
{
    for (uint16_t id = 1u; id <= 14u; id++)
    {
        (void) param_apply_one(id, rd_u32le(&p_block[(id - 1u) * 4u]));
    }
}

/* ---------------- 供給の停止 ---------------- */

static void stop_serving(void)
{
    if (g_state == BUSMOCK_STATE_SERVING)
    {
        g_state = BUSMOCK_STATE_READY;
    }
}

/* ---------------- フレーム処理 ---------------- */

static void handle_frame(uint8_t type, const uint8_t * p_pl, uint16_t length, uint32_t now_ms)
{
    switch (type)
    {
        case BUSMOCK_FT_HELLO:
        case BUSMOCK_FT_STATUS_REQ:
            send_status();
            break;

        case BUSMOCK_FT_LOAD_BEGIN:
            if (g_state == BUSMOCK_STATE_SERVING)
            {
                g_stats.errors++; /* 供給中の積み替えは受けない */
                break;
            }
            if (length < 8u)
            {
                g_stats.errors++;
                break;
            }
            /* 総メッセージ数／総語数は参考情報。容量判定は実書込み時に行う */
            g_load_words        = 0u;
            g_stats.stored_msgs = 0u;
            g_stats.served_msgs = 0u;
            g_stats.bus_reads   = 0u;
            g_word_pos          = 0u;
            g_state             = BUSMOCK_STATE_LOADING;
            break;

        case BUSMOCK_FT_LOAD_DATA:
        {
            if (g_state != BUSMOCK_STATE_LOADING)
            {
                g_stats.errors++;
                break;
            }
            bool overflow = false;
            for (uint32_t i = 0u; (i + 1u) < (uint32_t) length; i += 2u)
            {
                if (g_load_words < g_buf_words)
                {
                    g_buf[g_load_words++] =
                        (uint16_t) ((uint16_t) p_pl[i] | ((uint16_t) p_pl[i + 1u] << 8));
                }
                else
                {
                    overflow = true;
                }
            }
            if (overflow)
            {
                g_stats.errors++; /* フレーム単位で1回だけ数える */
            }
            break;
        }

        case BUSMOCK_FT_LOAD_END:
            if (g_state != BUSMOCK_STATE_LOADING)
            {
                g_stats.errors++;
                break;
            }
            if ((g_load_words % BUSMOCK_MSG_WORDS) != 0u)
            {
                g_stats.errors++; /* 端数語は切り捨てる */
            }
            g_stats.stored_msgs = g_load_words / BUSMOCK_MSG_WORDS;
            g_word_pos          = 0u;
            g_state             = BUSMOCK_STATE_READY;
            send_status(); /* 受領総数を STATUS で返す（protocol.md） */
            break;

        case BUSMOCK_FT_SET_PARAM_ALL:
            if (length != BUSMOCK_PARAM_ALL_SIZE)
            {
                g_stats.errors++;
                break;
            }
            param_all_parse(p_pl);
            send_status();
            break;

        case BUSMOCK_FT_SET_PARAM_ONE:
            if (length < 6u)
            {
                g_stats.errors++;
                break;
            }
            if (!param_apply_one((uint16_t) ((uint16_t) p_pl[0] | ((uint16_t) p_pl[1] << 8)),
                                 rd_u32le(&p_pl[2])))
            {
                g_stats.errors++; /* 未知ID */
            }
            send_status();
            break;

        case BUSMOCK_FT_GET_PARAM_ALL:
        {
            uint8_t block[BUSMOCK_PARAM_ALL_SIZE];
            param_all_serialize(block);
            send_frame(BUSMOCK_FT_PARAM_ALL, block, (uint16_t) sizeof block);
            break;
        }

        case BUSMOCK_FT_START:
            if ((g_state != BUSMOCK_STATE_READY) || (g_stats.stored_msgs == 0u))
            {
                g_stats.errors++; /* 供給可能でない／蓄積なし */
                send_status();
                break;
            }
            if (length < 14u)
            {
                g_stats.errors++;
                break;
            }
            g_mode              = (busmock_send_mode_t) p_pl[0];
            g_rate_msgs_per_sec = rd_u32le(&p_pl[1]);
            g_stop_cond         = p_pl[5];
            g_stop_value        = rd_u32le(&p_pl[6]);
            g_seed              = rd_u32le(&p_pl[10]);
            g_word_pos          = 0u;
            g_stats.served_msgs = 0u;
            g_stats.bus_reads   = 0u;
            g_stats.scans_done  = 0u;
            g_sectors_run       = 0u;
            g_start_ms          = now_ms;
            g_last_poll_ms      = now_ms;
            g_tokens_milli      = 1000u; /* 最初の1通は即時開始可 */
            g_state             = BUSMOCK_STATE_SERVING;
            send_status();
            {
                /* 再実行可能性のため、開始条件をログに残す */
                char msg[64];
                (void) snprintf(msg, sizeof msg, "START mode=%u rate=%lu seed=%lu",
                                (unsigned) g_mode,
                                (unsigned long) g_rate_msgs_per_sec,
                                (unsigned long) g_seed);
                busmock_core_send_log(msg);
            }
            break;

        case BUSMOCK_FT_STOP:
            stop_serving();
            send_status();
            break;

        default:
            g_stats.errors++; /* 未知の種別 */
            break;
    }
}

/* ---------------- 受信ストリーム解析 ---------------- */

static uint8_t  g_rx_buf[5u + BUSMOCK_FRAME_MAX_PAYLOAD + 2u];
static uint32_t g_rx_have;

void busmock_core_rx_bytes(const uint8_t * p_data, uint32_t length, uint32_t now_ms)
{
    while (length > 0u)
    {
        uint32_t room = (uint32_t) sizeof g_rx_buf - g_rx_have;
        uint32_t take = (length < room) ? length : room;
        if (take == 0u)
        {
            /* バッファが埋まったまま進まない場合は先頭を捨てて再同期 */
            g_rx_have = 0u;
            take      = (length < (uint32_t) sizeof g_rx_buf) ? length
                                                              : (uint32_t) sizeof g_rx_buf;
        }
        memcpy(&g_rx_buf[g_rx_have], p_data, take);
        g_rx_have += take;
        p_data    += take;
        length    -= take;

        /* 取り込めるだけフレームを処理する */
        uint32_t pos = 0u;
        while ((g_rx_have - pos) >= 7u)
        {
            if ((g_rx_buf[pos] != 0xAAu) || (g_rx_buf[pos + 1u] != 0x55u))
            {
                pos++; /* 同期外れ：1バイト捨てて探し直す */
                continue;
            }
            uint16_t flen = (uint16_t) ((uint16_t) g_rx_buf[pos + 3u] |
                                        ((uint16_t) g_rx_buf[pos + 4u] << 8));
            if (flen > BUSMOCK_FRAME_MAX_PAYLOAD)
            {
                pos++; /* 長さ異常：同期し直す */
                continue;
            }
            if ((g_rx_have - pos) < (uint32_t) (5u + flen + 2u))
            {
                break; /* まだ揃っていない */
            }
            uint16_t crc_rx = (uint16_t) ((uint16_t) g_rx_buf[pos + 5u + flen] |
                                          ((uint16_t) g_rx_buf[pos + 6u + flen] << 8));
            if (busmock_crc16_ccitt(&g_rx_buf[pos + 2u], (uint32_t) (3u + flen)) != crc_rx)
            {
                g_stats.errors++; /* CRC不一致：このフレームは捨てる */
            }
            else
            {
                handle_frame(g_rx_buf[pos + 2u], &g_rx_buf[pos + 5u], flen, now_ms);
            }
            pos += (uint32_t) (5u + flen + 2u);
        }
        if (pos > 0u)
        {
            memmove(g_rx_buf, &g_rx_buf[pos], g_rx_have - pos);
            g_rx_have -= pos;
        }
    }
}

/* ---------------- 周期処理・セクタ ---------------- */

void busmock_core_poll(uint32_t now_ms)
{
    if (g_state != BUSMOCK_STATE_SERVING)
    {
        g_last_poll_ms = now_ms;
        return;
    }

    /* ペーシング補充：rate[msg/s] ×dt[ms] ＝ milli-msg */
    uint32_t dt = now_ms - g_last_poll_ms;
    g_last_poll_ms = now_ms;
    if ((g_rate_msgs_per_sec > 0u) && (dt > 0u))
    {
        uint64_t add = (uint64_t) g_rate_msgs_per_sec * (uint64_t) dt;
        uint64_t tot = (uint64_t) g_tokens_milli + add;
        uint64_t cap = (uint64_t) g_rate_msgs_per_sec * 1000u; /* 1秒分まで */
        g_tokens_milli = (uint32_t) ((tot > cap) ? cap : tot);
    }

    /* 停止条件2：経過時間 */
    if ((g_stop_cond == 2u) && ((now_ms - g_start_ms) >= g_stop_value))
    {
        stop_serving();
    }
}

void busmock_core_on_sector_tick(void)
{
    g_stats.sector_sent++;
    if (g_state != BUSMOCK_STATE_SERVING)
    {
        return;
    }
    g_sectors_run++;
    if ((g_sectors_run % BUSMOCK_SECTORS_PER_REV) == 0u)
    {
        g_stats.scans_done++;
        /* 停止条件3：スキャン数 */
        if ((g_stop_cond == 3u) && (g_stats.scans_done >= g_stop_value))
        {
            stop_serving();
        }
    }
}

/* ---------------- 供給 ---------------- */

bool busmock_core_word_available(void)
{
    if ((g_state != BUSMOCK_STATE_SERVING) || (g_stats.stored_msgs == 0u))
    {
        return false;
    }
    if ((g_word_pos % BUSMOCK_MSG_WORDS) != 0u)
    {
        return true; /* 出し始めたメッセージは出し切る */
    }
    if (g_rate_msgs_per_sec == 0u)
    {
        return true; /* 上限なし（フラッド） */
    }
    return g_tokens_milli >= 1000u;
}

uint16_t busmock_core_current_word(void)
{
    if ((g_buf == NULL) || (g_stats.stored_msgs == 0u))
    {
        return 0u;
    }
    return g_buf[g_word_pos];
}

void busmock_core_on_word_read(uint32_t now_ms)
{
    (void) now_ms; /* 現時点では未使用（将来の遅延統計用） */
    if ((g_state != BUSMOCK_STATE_SERVING) || (g_stats.stored_msgs == 0u))
    {
        return;
    }
    g_stats.bus_reads++;

    /* メッセージ先頭語の消費でトークンを1通分引く */
    if (((g_word_pos % BUSMOCK_MSG_WORDS) == 0u) && (g_rate_msgs_per_sec > 0u))
    {
        g_tokens_milli = (g_tokens_milli >= 1000u) ? (g_tokens_milli - 1000u) : 0u;
    }

    uint32_t total_words = g_stats.stored_msgs * BUSMOCK_MSG_WORDS;
    g_word_pos++;
    if (g_word_pos >= total_words)
    {
        g_word_pos = 0u; /* 環状供給 */
    }

    if ((g_word_pos % BUSMOCK_MSG_WORDS) == 0u)
    {
        g_stats.served_msgs++;
        /* 停止条件1：総メッセージ数 */
        if ((g_stop_cond == 1u) && (g_stats.served_msgs >= g_stop_value))
        {
            stop_serving();
        }
    }
}

/* ---------------- ヘルスチェック ---------------- */

void busmock_core_note_hc_request(bool late)
{
    g_stats.hc_requests++;
    if (late)
    {
        g_stats.hc_late++;
    }
}

/* ---------------- 初期化・参照 ---------------- */

void busmock_core_init(uint16_t * buf, uint32_t buf_words, busmock_tx_fn_t tx_fn)
{
    g_buf       = buf;
    g_buf_words = buf_words;
    g_tx        = tx_fn;
    memset(&g_stats, 0, sizeof g_stats);
    busmock_params_init_defaults(&g_params);
    g_load_words   = 0u;
    g_word_pos     = 0u;
    g_rx_have      = 0u;
    g_state        = BUSMOCK_STATE_IDLE;
    g_mode         = BUSMOCK_MODE_FLOOD;
    g_tokens_milli = 0u;
}

uint8_t busmock_core_state(void)
{
    return g_state;
}

bool busmock_core_serving(void)
{
    return g_state == BUSMOCK_STATE_SERVING;
}

const busmock_params_t * busmock_core_params(void)
{
    return &g_params;
}

const busmock_stats_t * busmock_core_stats(void)
{
    return &g_stats;
}
