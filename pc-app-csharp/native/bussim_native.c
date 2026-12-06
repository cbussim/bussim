/*
 * bussim_native.c - BusSim ネイティブ DLL の実装
 *
 * 既存の C 資産への薄いラッパ。既存コードは一切変更せず、
 * 公開 API だけを組み合わせて使う：
 *   生成 … seqgen_generate
 *   構築 … seq_frame_build ＋ tb_frame（CRC 照合を含む）
 *   実行 … seq_runner_exec（基準ランと同一手順）
 *   検証 … seq_validate ／ sv_check_bindings
 * 変換（ev_t ⇔ 48バイト記録）は seq_codec の正本を使う。
 */
#define BUSSIM_BUILD 1
#include "bussim_native.h"

#include <stdlib.h>
#include <string.h>

#include "seqwire.h"
#include "seq_codec.h"
#include "seqgen.h"
#include "table_builder.h"
#include "seq_run.h"
#include "seq_validate.h"

uint32_t bs_abi_version(void) { return 0x00010000u; }

uint16_t bs_crc16(const uint8_t * data, uint32_t len)
{
    return seq_crc16(data, len);
}

uint32_t bs_crc32(const uint8_t * data, uint32_t len)
{
    return seq_crc32(data, len);
}

void bs_default_val_params(bs_val_params_t * p)
{
    if (p == NULL) return;
    memset(p, 0, sizeof(*p));
    /* 段階4の基準条件（test_validate の base_input と同一） */
    p->resident_event_cap = 6400;
    p->stream_region_bytes = 150000;
    p->streaming_supported = 0;
    p->profile_setup_us = 1;          /* 仮値。実値は U-T1 で確定 */
    p->backend_min_interval_us = 1;
    p->arm_lead_us = 2000;
    p->peer_rate_words_per_us = 0.14; /* 7語 / 50µs */
    p->peer_response_delay_us = 0;
    p->step_us = 10;
    p->late_tol_us = 200;
    p->scan_us = 4000000;
}

/* ---------- 生成 ---------- */

static void fill_gen_cfg(const bs_gen_cfg_t * in, seqgen_cfg_t * out)
{
    seqgen_default_cfg(out);
    if (in == NULL) return;
    out->n_targets = in->n_targets;
    out->replies_per = in->replies_per;
    out->words_per_msg = in->words_per_msg;
    out->sweep_every = in->sweep_every;
    out->scan_us = in->scan_us;
    out->spacing_us = in->spacing_us;
    out->sector_period_us = in->sector_period_us;
    out->health_period_us = in->health_period_us;
    out->seed = in->seed;
    out->dist = (in->dist == 1) ? SEQGEN_UNIFORM : SEQGEN_EMS6;
    /* 0 は「既定を使う」ではなく seqgen の意味どおりに扱う
     * 項目もあるため、呼び出し側は既定値を埋めて渡す前提。
     * ただし周期 0 の除算を避けるため、0 なら既定に戻す */
    seqgen_cfg_t d;
    seqgen_default_cfg(&d);
    if (out->scan_us == 0) out->scan_us = d.scan_us;
    if (out->sector_period_us == 0) out->sector_period_us = d.sector_period_us;
    if (out->health_period_us == 0) out->health_period_us = d.health_period_us;
    if (out->words_per_msg == 0) out->words_per_msg = d.words_per_msg;
}

int32_t bs_generate(const bs_gen_cfg_t * cfg_in,
                    uint8_t * records_out, uint32_t records_cap_bytes,
                    uint16_t * words_out, uint32_t words_cap,
                    bs_desc_t * descs_out,
                    uint32_t * n_events, uint32_t * n_words,
                    uint32_t * table_crc32, uint32_t * data_crc32)
{
    seqgen_cfg_t cfg;
    fill_gen_cfg(cfg_in, &cfg);

    /* 容量は見積りから始め、不足したら倍増して再試行する */
    uint32_t msgs = cfg.n_targets * cfg.replies_per;
    if (cfg.sweep_every != 0) msgs += msgs / cfg.sweep_every;
    uint32_t ev_cap = msgs * 2 + cfg.scan_us / cfg.sector_period_us
                    + cfg.scan_us / cfg.health_period_us + 64;
    uint32_t w_cap = msgs * cfg.words_per_msg + 64;
    seqgen_out_t gen;
    int rc = -1;
    for (int attempt = 0; attempt < 6; attempt++) {
        memset(&gen, 0, sizeof(gen));
        gen.events_cap = ev_cap;
        gen.words_cap = w_cap;
        gen.events = (ev_t *)malloc(sizeof(ev_t) * ev_cap);
        gen.words = (uint16_t *)malloc(sizeof(uint16_t) * w_cap);
        if (gen.events == NULL || gen.words == NULL) {
            free(gen.events); free(gen.words);
            return BS_ERR_GENERATE;
        }
        rc = seqgen_generate(&cfg, &gen);
        if (rc == 0) break;
        free(gen.events); free(gen.words);
        ev_cap *= 2; w_cap *= 2;
    }
    if (rc != 0) return BS_ERR_GENERATE;

    /* CRC はバッファの有無によらず計算する */
    uint32_t tcrc = 0, dcrc = 0;
    uint8_t rec[SEQ_REC_SIZE];
    for (int d = 0; d < BS_GEN_N_DESCS; d++) {
        const seq_desc_t * sd = &gen.descs[d];
        for (uint32_t i = 0; i < sd->n_events; i++) {
            seq_rec_pack(&sd->events[i], sd->seq_id, rec);
            tcrc = seq_crc32_update(tcrc, rec, SEQ_REC_SIZE);
        }
    }
    {
        /* 語列は2バイト単位でそのまま CRC 対象（LE 前提は
         * seq_sender と同一） */
        dcrc = seq_crc32((const uint8_t *)gen.words,
                         gen.n_words * 2u);
    }
    if (n_events != NULL) *n_events = gen.n_events;
    if (n_words != NULL) *n_words = gen.n_words;
    if (table_crc32 != NULL) *table_crc32 = tcrc;
    if (data_crc32 != NULL) *data_crc32 = dcrc;
    if (descs_out != NULL) {
        for (int d = 0; d < BS_GEN_N_DESCS; d++) {
            descs_out[d].seq_id = gen.descs[d].seq_id;
            descs_out[d].arb_prio = gen.descs[d].arb_prio;
            descs_out[d].n_events = gen.descs[d].n_events;
            descs_out[d].budget_max_events = gen.descs[d].budget_max_events;
            descs_out[d].progress_window = gen.descs[d].progress_window;
        }
    }
    int32_t result = 0;
    if (records_out != NULL) {
        if (records_cap_bytes < gen.n_events * SEQ_REC_SIZE) {
            result = BS_ERR_CAPACITY;
        } else {
            uint8_t * w = records_out;
            for (int d = 0; d < BS_GEN_N_DESCS; d++) {
                const seq_desc_t * sd = &gen.descs[d];
                for (uint32_t i = 0; i < sd->n_events; i++) {
                    seq_rec_pack(&sd->events[i], sd->seq_id, w);
                    w += SEQ_REC_SIZE;
                }
            }
        }
    }
    if (words_out != NULL) {
        if (words_cap < gen.n_words) result = BS_ERR_CAPACITY;
        else memcpy(words_out, gen.words, gen.n_words * 2u);
    }
    free(gen.events);
    free(gen.words);
    return result;
}

/* ---------- 実行 ---------- */

/* フレームを組み立てて tb へ投入する内部送信 */
static int feed_frame(tb_t * tb, uint8_t type,
                      const uint8_t * payload, uint32_t len,
                      tb_result_t * out_r)
{
    static uint8_t fbuf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    uint32_t fl = seq_frame_build(fbuf, sizeof(fbuf), type, payload, len);
    if (fl == 0) return -1;
    *out_r = tb_frame(tb, fbuf, fl);
    return 0;
}

int32_t bs_run(const uint8_t * records,
               const bs_desc_t * descs, uint32_t n_descs,
               const uint16_t * words, uint32_t n_words,
               uint16_t region_id, uint32_t generation,
               double rate_words_per_us, uint64_t t_limit,
               uint8_t * log_out, uint32_t log_cap_bytes,
               bs_metrics_t * metrics)
{
    if (records == NULL || descs == NULL || n_descs == 0 ||
        n_descs > BS_MAX_SEQS || (words == NULL && n_words > 0))
        return BS_ERR_ARG;
    uint32_t total_events = 0;
    for (uint32_t i = 0; i < n_descs; i++) total_events += descs[i].n_events;
    if (total_events == 0) return BS_ERR_ARG;
    if (log_out != NULL && log_cap_bytes < total_events * SEQ_LOGREC_SIZE)
        return BS_ERR_CAPACITY;

    uint32_t tcrc = seq_crc32(records, total_events * SEQ_REC_SIZE);
    uint32_t dcrc = seq_crc32((const uint8_t *)words, n_words * 2u);

    ev_t * ev_buf = (ev_t *)malloc(sizeof(ev_t) * total_events);
    uint16_t * w_buf = (uint16_t *)malloc(sizeof(uint16_t) *
                                          (n_words != 0 ? n_words : 1));
    if (ev_buf == NULL || w_buf == NULL) {
        free(ev_buf); free(w_buf);
        return BS_ERR_BUILD;
    }
    if (n_words > 0) memcpy(w_buf, words, n_words * 2u);

    tb_t tb;
    tb_init(&tb, ev_buf, total_events, w_buf, n_words);
    tb_result_t r = TB_OK;
    int bad = 0;

    /* BEGIN */
    {
        uint8_t p[21 + SEQ_MAX_SEQS * 18 + 10];
        uint8_t * q = p;
        *q++ = SEQ_SUB_BEGIN;
        seq_put_u32(q, total_events); q += 4;
        seq_put_u32(q, n_words); q += 4;
        seq_put_u16(q, (uint16_t)n_descs); q += 2;
        seq_put_u16(q, 1); q += 2;
        seq_put_u32(q, tcrc); q += 4;
        seq_put_u32(q, dcrc); q += 4;
        for (uint32_t i = 0; i < n_descs; i++) {
            *q++ = descs[i].seq_id;
            *q++ = descs[i].arb_prio;
            seq_put_u32(q, descs[i].n_events); q += 4;
            seq_put_u64(q, descs[i].budget_max_events); q += 8;
            seq_put_u32(q, descs[i].progress_window); q += 4;
        }
        seq_put_u16(q, region_id); q += 2;
        seq_put_u32(q, n_words); q += 4;
        seq_put_u32(q, generation); q += 4;
        if (feed_frame(&tb, SEQ_TYPE_SEQ, p, (uint32_t)(q - p), &r) != 0 ||
            r != TB_OK) bad = 1;
    }
    /* DATA */
    for (uint32_t idx = 0; idx < total_events && !bad;) {
        uint32_t cnt = total_events - idx;
        if (cnt > SEQ_DATA_MAX_RECS) cnt = SEQ_DATA_MAX_RECS;
        static uint8_t p[7 + SEQ_DATA_MAX_RECS * SEQ_REC_SIZE];
        seq_put_u32(p + 1, idx);
        seq_put_u16(p + 5, (uint16_t)cnt);
        p[0] = SEQ_SUB_DATA;
        memcpy(p + 7, records + (size_t)idx * SEQ_REC_SIZE,
               (size_t)cnt * SEQ_REC_SIZE);
        if (feed_frame(&tb, SEQ_TYPE_SEQ, p,
                       7u + cnt * SEQ_REC_SIZE, &r) != 0 || r != TB_OK)
            bad = 1;
        idx += cnt;
    }
    /* RDATA */
    for (uint32_t off = 0; off < n_words && !bad;) {
        uint32_t cnt = n_words - off;
        if (cnt > SEQ_RDATA_MAX_WORDS) cnt = SEQ_RDATA_MAX_WORDS;
        static uint8_t p[9 + SEQ_RDATA_MAX_WORDS * 2];
        p[0] = SEQ_SUB_RDATA;
        seq_put_u16(p + 1, region_id);
        seq_put_u32(p + 3, off);
        seq_put_u16(p + 7, (uint16_t)cnt);
        memcpy(p + 9, words + off, (size_t)cnt * 2u);
        if (feed_frame(&tb, SEQ_TYPE_SEQ, p, 9u + cnt * 2u, &r) != 0 ||
            r != TB_OK) bad = 1;
        off += cnt;
    }
    /* END + START */
    if (!bad) {
        uint8_t p[9];
        p[0] = SEQ_SUB_END;
        seq_put_u32(p + 1, total_events);
        seq_put_u32(p + 5, n_words);
        if (feed_frame(&tb, SEQ_TYPE_SEQ, p, 9, &r) != 0 ||
            r != TB_COMMITTED) bad = 1;
    }
    if (!bad) {
        uint8_t p[8];
        seq_put_u32(p, tcrc);
        seq_put_u32(p + 4, dcrc);
        if (feed_frame(&tb, SEQ_TYPE_START, p, 8, &r) != 0 ||
            r != TB_OK) bad = 1;
    }
    if (bad) {
        free(ev_buf); free(w_buf);
        return BS_ERR_BUILD;
    }

    static seq_runner_t runner;
    int rc = seq_runner_exec(&runner, &tb, rate_words_per_us, t_limit);
    if (rc != 0) {
        free(ev_buf); free(w_buf);
        return BS_ERR_RUN;
    }
    if (metrics != NULL) {
        metrics->presents = runner.m.presents;
        metrics->ok = runner.m.ok;
        metrics->late = runner.m.late;
        metrics->contention = runner.m.contention;
        metrics->other = runner.m.other;
        metrics->underrun = runner.m.underrun;
        metrics->max_delay = runner.m.max_delay;
        metrics->served = runner.m.served;
        metrics->all_done = runner.m.all_done;
        metrics->end_t = runner.m.end_t;
        metrics->log_count = runner.m.log_count;
        metrics->validate_errors = runner.m.validate_errors;
    }
    if (log_out != NULL) {
        for (uint32_t i = 0; i < runner.m.log_count; i++)
            seq_logrec_pack(engine_log(runner.eng, i),
                            log_out + (size_t)i * SEQ_LOGREC_SIZE);
    }
    /* engine_create は単一の calloc で内部に別のヒープを
     * 持たないため、記録を取り出した後に解放できる */
    free(runner.eng);
    free(ev_buf);
    free(w_buf);
    return 0;
}

/* ---------- 検証 ---------- */

static int unpack_descs(const uint8_t * records,
                        const bs_desc_t * descs, uint32_t n_descs,
                        ev_t ** evs_out, seq_desc_t ** sds_out)
{
    uint32_t total = 0;
    for (uint32_t i = 0; i < n_descs; i++) total += descs[i].n_events;
    if (total == 0) return -1;
    ev_t * evs = (ev_t *)malloc(sizeof(ev_t) * total);
    seq_desc_t * sds = (seq_desc_t *)calloc(n_descs, sizeof(seq_desc_t));
    if (evs == NULL || sds == NULL) { free(evs); free(sds); return -1; }
    uint32_t off = 0;
    for (uint32_t i = 0; i < n_descs; i++) {
        for (uint32_t k = 0; k < descs[i].n_events; k++)
            seq_rec_unpack(records + (size_t)(off + k) * SEQ_REC_SIZE,
                           &evs[off + k]);
        sds[i].seq_id = descs[i].seq_id;
        sds[i].arb_prio = descs[i].arb_prio;
        sds[i].events = &evs[off];
        sds[i].n_events = descs[i].n_events;
        sds[i].budget_max_events = descs[i].budget_max_events;
        sds[i].progress_window = descs[i].progress_window;
        off += descs[i].n_events;
    }
    *evs_out = evs;
    *sds_out = sds;
    return 0;
}

static void copy_findings(const vf_t * src, uint32_t n,
                          bs_finding_t * out, uint32_t cap)
{
    if (out == NULL) return;
    uint32_t m = n < cap ? n : cap;
    for (uint32_t i = 0; i < m; i++) {
        memcpy(out[i].rule, src[i].rule, sizeof(out[i].rule));
        out[i].sev = (int32_t)src[i].sev;
        out[i].ev_index = src[i].ev_index;
        memcpy(out[i].detail, src[i].detail, sizeof(out[i].detail));
    }
}

static void copy_summary(const sv_summary_t * s, bs_val_summary_t * out)
{
    if (out == NULL) return;
    out->n_errors = s->n_errors;
    out->n_warnings = s->n_warnings;
    out->model_valid = s->model_valid;
    out->model_max_queue = s->model_max_queue;
    out->model_max_delay = s->model_max_delay;
    out->model_late_count = s->model_late_count;
    out->model_total_wait = s->model_total_wait;
}

int32_t bs_validate(const uint8_t * records,
                    const bs_desc_t * descs, uint32_t n_descs,
                    uint32_t total_words,
                    const bs_val_params_t * params,
                    bs_finding_t * out, uint32_t out_cap,
                    bs_val_summary_t * summary)
{
    if (records == NULL || descs == NULL || params == NULL ||
        n_descs == 0 || n_descs > BS_MAX_SEQS)
        return BS_ERR_ARG;
    ev_t * evs = NULL;
    seq_desc_t * sds = NULL;
    if (unpack_descs(records, descs, n_descs, &evs, &sds) != 0)
        return BS_ERR_ARG;

    sv_input_t in;
    memset(&in, 0, sizeof(in));
    in.descs = sds;
    in.n_descs = n_descs;
    in.total_words = total_words;
    in.resident_event_cap = params->resident_event_cap;
    in.stream_region_bytes = params->stream_region_bytes;
    in.streaming_supported = params->streaming_supported;
    in.stream_window_words = params->stream_window_words;
    in.stream_rate_words_per_us = params->stream_rate_words_per_us;
    in.profile_setup_us = params->profile_setup_us;
    in.backend_min_interval_us = params->backend_min_interval_us;
    in.arm_lead_us = params->arm_lead_us;
    in.peer_rate_words_per_us = params->peer_rate_words_per_us;
    in.peer_response_delay_us = params->peer_response_delay_us;
    in.step_us = params->step_us;
    in.late_tol_us = params->late_tol_us;
    in.scan_us = params->scan_us;

    vf_t * finds = NULL;
    if (out != NULL && out_cap > 0)
        finds = (vf_t *)malloc(sizeof(vf_t) * out_cap);
    sv_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    uint32_t nf = seq_validate(&in, finds, finds ? out_cap : 0, &sum);
    if (finds != NULL) {
        copy_findings(finds, nf, out, out_cap);
        free(finds);
    }
    copy_summary(&sum, summary);
    free(evs);
    free(sds);
    return (int32_t)nf;
}

int32_t bs_check_ssr_bindings(bs_finding_t * out, uint32_t out_cap,
                              bs_val_summary_t * summary)
{
    pin_cap_t board[64];
    uint32_t nb = sv_board_ra8d(board, 64);
    binding_t binds[64];
    uint32_t nbd = sv_binding_ssr_bus16(binds, 64);
    vf_t * finds = NULL;
    if (out != NULL && out_cap > 0)
        finds = (vf_t *)malloc(sizeof(vf_t) * out_cap);
    sv_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    uint32_t nf = sv_check_bindings(binds, nbd, board, nb, 16, 14,
                                    finds, finds ? out_cap : 0, &sum);
    if (finds != NULL) {
        copy_findings(finds, nf, out, out_cap);
        free(finds);
    }
    copy_summary(&sum, summary);
    return (int32_t)nf;
}
