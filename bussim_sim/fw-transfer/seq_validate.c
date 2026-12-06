/*
 * seq_validate.c - 静的検証器の実装
 */
#include "seq_validate.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    vf_t * out;
    uint32_t cap;
    uint32_t n;
    sv_summary_t * sum;
} vf_ctx_t;

static void emit(vf_ctx_t * c, const char * rule, vf_sev_t sev,
                 uint32_t ev_index, const char * fmt, ...)
{
    if (sev == VF_ERROR) c->sum->n_errors++;
    else if (sev == VF_WARNING) c->sum->n_warnings++;
    if (c->n < c->cap) {
        vf_t * f = &c->out[c->n];
        strncpy(f->rule, rule, sizeof(f->rule) - 1);
        f->rule[sizeof(f->rule) - 1] = '\0';
        f->sev = sev;
        f->ev_index = ev_index;
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(f->detail, sizeof(f->detail), fmt, ap);
        va_end(ap);
    }
    c->n++;
}

/* PRESENT を予定時刻順に集める（全シーケンス横断） */
typedef struct { uint64_t t; uint32_t words; uint32_t gidx; } sv_pres_t;

static int cmp_pres(const void * a, const void * b)
{
    uint64_t x = ((const sv_pres_t *)a)->t, y = ((const sv_pres_t *)b)->t;
    return (x > y) - (x < y);
}

uint32_t seq_validate(const sv_input_t * in, vf_t * out, uint32_t out_cap,
                      sv_summary_t * summary)
{
    sv_summary_t local_sum;
    if (summary == NULL) summary = &local_sum;
    memset(summary, 0, sizeof(*summary));
    vf_ctx_t c = { out, out_cap, 0, summary };

    uint32_t total_events = 0;
    for (uint32_t d = 0; d < in->n_descs; d++)
        total_events += in->descs[d].n_events;

    /* ---------- V-305：容量（常駐／逐次補充を別々に評価） ---------- */
    {
        uint32_t data_bytes = in->total_words * 2u;
        int resident_ok = (total_events <= in->resident_event_cap) &&
                          (data_bytes <= in->stream_region_bytes);
        if (resident_ok) {
            emit(&c, "V-305", VF_INFO, UINT32_MAX,
                 "resident OK: events %u <= cap %u, data %u B <= region %u B",
                 total_events, in->resident_event_cap, data_bytes,
                 in->stream_region_bytes);
        } else if (!in->streaming_supported) {
            emit(&c, "V-305", VF_ERROR, UINT32_MAX,
                 "resident exceeded (events %u vs cap %u, data %u B vs "
                 "region %u B) and streaming is NOT implemented: "
                 "no streaming-based pass is given",
                 total_events, in->resident_event_cap, data_bytes,
                 in->stream_region_bytes);
        } else {
            /* 逐次補充の静的確認：窓と補充スループットが
             * ピーク消費（3.5°窓の最大到着語数）を上回ること */
            uint32_t win_us = (uint32_t)((uint64_t)in->scan_us * 35u / 3600u);
            uint32_t peak_words = 0;
            /* 到着語数の最大窓（PRESENT の length を窓で集計） */
            for (uint32_t d = 0; d < in->n_descs; d++) {
                const ev_t * evs = in->descs[d].events;
                for (uint32_t i = 0; i < in->descs[d].n_events; i++) {
                    if (evs[i].action != EV_PRESENT ||
                        evs[i].time_kind != TK_ABS)
                        continue;
                    uint32_t w = 0;
                    for (uint32_t d2 = 0; d2 < in->n_descs; d2++) {
                        const ev_t * e2 = in->descs[d2].events;
                        for (uint32_t j = 0; j < in->descs[d2].n_events; j++) {
                            if (e2[j].action == EV_PRESENT &&
                                e2[j].time_kind == TK_ABS &&
                                e2[j].time >= evs[i].time &&
                                e2[j].time < evs[i].time + win_us)
                                w += e2[j].length;
                        }
                    }
                    if (w > peak_words) peak_words = w;
                }
            }
            double need_rate = (win_us > 0)
                ? (double)peak_words / (double)win_us : 0.0;
            if (in->stream_window_words >= peak_words &&
                in->stream_rate_words_per_us > need_rate) {
                emit(&c, "V-305", VF_INFO, UINT32_MAX,
                     "streaming OK (static): window %u words >= peak %u, "
                     "rate %.3f > need %.3f words/us",
                     in->stream_window_words, peak_words,
                     in->stream_rate_words_per_us, need_rate);
            } else {
                emit(&c, "V-305", VF_ERROR, UINT32_MAX,
                     "streaming insufficient: window %u vs peak %u words, "
                     "rate %.3f vs need %.3f words/us",
                     in->stream_window_words, peak_words,
                     in->stream_rate_words_per_us, need_rate);
            }
        }
    }

    /* ---------- V-204 / V-306（静的）：同一信号の連続操作間隔 ---------- */
    for (uint32_t d = 0; d < in->n_descs; d++) {
        const ev_t * evs = in->descs[d].events;
        uint32_t base = 0;
        for (uint32_t dd = 0; dd < d; dd++) base += in->descs[dd].n_events;
        int64_t last_t[256];
        for (int i = 0; i < 256; i++) last_t[i] = -1;
        for (uint32_t i = 0; i < in->descs[d].n_events; i++) {
            const ev_t * e = &evs[i];
            if (e->action != EV_IRQ_SET || e->time_kind != TK_ABS)
                continue;
            uint32_t line = e->aux & 0xFFu;
            if (last_t[line] >= 0) {
                uint64_t gap = e->time - (uint64_t)last_t[line];
                if (gap < in->profile_setup_us)
                    emit(&c, "V-204", VF_ERROR, base + i,
                         "signal %u: structural interval %llu us < profile "
                         "setup/hold %u us (waveform margin itself is a "
                         "bench measurement, not covered by this pass)",
                         line, (unsigned long long)gap, in->profile_setup_us);
                if (gap < in->backend_min_interval_us)
                    emit(&c, "V-306", VF_ERROR, base + i,
                         "signal %u: scheduled interval %llu us < backend "
                         "min interval %u us",
                         line, (unsigned long long)gap,
                         in->backend_min_interval_us);
            }
            last_t[line] = (int64_t)e->time;
        }
    }

    /* ---------- PRESENT の収集（V-206 / V-307 / モデル用） ---------- */
    static sv_pres_t pres[40000];
    uint32_t np = 0;
    uint32_t same_time_pairs = 0;
    for (uint32_t d = 0; d < in->n_descs; d++) {
        const ev_t * evs = in->descs[d].events;
        uint32_t base = 0;
        for (uint32_t dd = 0; dd < d; dd++) base += in->descs[dd].n_events;
        for (uint32_t i = 0; i < in->descs[d].n_events; i++) {
            if (evs[i].action == EV_PRESENT && evs[i].time_kind == TK_ABS &&
                np < 40000u) {
                pres[np].t = evs[i].time;
                pres[np].words = evs[i].length;
                pres[np].gidx = base + i;
                np++;
            }
        }
    }
    qsort(pres, np, sizeof(sv_pres_t), cmp_pres);
    for (uint32_t i = 1; i < np; i++)
        if (pres[i].t == pres[i - 1].t) same_time_pairs++;

    /* ---------- V-206：調停で直列化される重なり ---------- */
    if (same_time_pairs > 0)
        emit(&c, "V-206", VF_WARNING, UINT32_MAX,
             "%u same-time PRESENT overlaps will be serialised by "
             "arbitration (delay estimate: see V-308 model)",
             same_time_pairs);

    /* ---------- V-307：アーミング期限（静的） ---------- */
    if (in->arm_lead_us > 0 && np > 1) {
        uint32_t tight = 0;
        for (uint32_t i = 1; i < np; i++)
            if (pres[i].t - pres[i - 1].t < in->arm_lead_us) tight++;
        if (tight > 0)
            emit(&c, "V-307", VF_WARNING, UINT32_MAX,
                 "%u of %u present gaps are shorter than arm lead %u us: "
                 "GPT registration must complete inside the service "
                 "window instead (registration deadline, distinct from "
                 "signal start time; start error is a bench measurement)",
                 tight, np - 1, in->arm_lead_us);
    }

    /* ---------- V-308 ＋ V-306準静的：対向機モデルでの再評価 ---------- */
    if (in->peer_rate_words_per_us <= 0.0) {
        emit(&c, "V-308", VF_WARNING, UINT32_MAX,
             "no peer condition declared: stall evaluation is INVALID "
             "without peer read rate/response delay (rule V-308). "
             "Not a pass.");
    } else {
        double completion = 0.0;
        uint32_t max_q = 0;
        int64_t max_delay = 0;
        uint32_t late = 0;
        uint64_t total_wait = 0;
        static double comp[40000];
        for (uint32_t i = 0; i < np; i++) {
            double service = (double)pres[i].words /
                             in->peer_rate_words_per_us
                             + (double)in->peer_response_delay_us;
            double start = (double)pres[i].t > completion
                           ? (double)pres[i].t : completion;
            if (in->step_us > 0) {
                /* 開始はステップ格子へ切り上げ（エンジンの実行粒度） */
                double g = (double)in->step_us;
                start = ((uint64_t)((start + g - 1.0) / g)) * g;
            }
            double delay = start - (double)pres[i].t;
            completion = start + service;
            comp[i] = completion;
            uint32_t q = 0;
            for (uint32_t j = 0; j < i; j++)
                if (comp[j] > (double)pres[i].t) q++;
            if (q > max_q) max_q = q;
            if ((int64_t)(delay + 0.5) > max_delay)
                max_delay = (int64_t)(delay + 0.5);
            if (delay > (double)in->late_tol_us) late++;
            total_wait += (uint64_t)(delay + 0.5);
        }
        summary->model_valid = 1;
        summary->model_max_queue = max_q;
        summary->model_max_delay = max_delay;
        summary->model_late_count = late;
        summary->model_total_wait = total_wait;
        emit(&c, "V-308", late > 0 ? VF_WARNING : VF_INFO, UINT32_MAX,
             "peer model (rate %.3f words/us, resp delay %u us): "
             "max queue %u, max delay %lld us, predicted late %u "
             "(serialised-order re-evaluation, V-306 quasi-static)",
             in->peer_rate_words_per_us, in->peer_response_delay_us,
             max_q, (long long)max_delay, late);
    }

    return c.n;
}

/* ================= V-205：バインディング検証 ================= */

uint32_t sv_board_ra8d(pin_cap_t * out, uint32_t cap)
{
    /* hardware-confirmation-2026-11-13 の事実のみ。
     * icu/gtioc: -1 は未確認（FSP ピン設定で確定する項目） */
    static const pin_cap_t tbl[] = {
        { "P112", 1, 0, 0 },
        { "P300", 1, 0, 0 }, { "P301", 1, 0, 0 }, { "P302", 1, 0, 0 },
        { "P303", 1, 0, 0 }, { "P304", 1, 0, 0 }, { "P305", 1, 0, 0 },
        { "P306", 1, 0, 0 }, { "P307", 1, 0, 0 }, { "P308", 1, 0, 0 },
        { "P309", 1, 0, 0 }, { "P310", 1, 0, 0 }, { "P311", 1, 0, 0 },
        { "P312", 1, 0, 0 },
        { "P601", 1, 0, 0 }, { "P602", 1, 0, 0 }, { "P603", 1, 0, 0 },
        { "P604", 1, 0, 0 }, { "P605", 1, 0, 0 }, { "P606", 1, 0, 0 },
        { "P607", 1, 0, 0 }, { "P609", 1, 0, 0 }, { "P610", 1, 0, 0 },
        { "P611", 1, 0, 0 }, { "P612", 1, 0, 0 }, { "P613", 1, 0, 0 },
        { "P614", 1, 0, 0 }, { "P615", 1, 0, 0 },
        { "PA00", 1, 0, 0 }, { "PA08", 1, 0, 0 },
        { "PA01", 1, -1, 0 },  /* RD。ICU 可否は U-T4 で未確認 */
        { "P001", 1, 1, 0 },   /* HC_REQ = IRQ7（バックエンド設計） */
        { "P206", 1, 1, -1 },  /* SECTOR。GTIOC 可否は FSP 確認事項 */
        { "P509", 1, 0, 0 },   /* NOTIFY（FLAG/IRQ2 兼用） */
        { "P510", 1, 0, 0 },   /* HC_RESP */
        { "P801", 0, 0, 0 },   /* コネクタ未配線（照合で判明） */
        { "P802", 0, 0, 0 },   /* コネクタ未配線（同上） */
    };
    uint32_t n = sizeof(tbl) / sizeof(tbl[0]);
    if (n > cap) n = cap;
    memcpy(out, tbl, n * sizeof(pin_cap_t));
    return n;
}

uint32_t sv_binding_ssr_bus16(binding_t * out, uint32_t cap)
{
    static const char * data_pins[16] = {
        "P601", "P602", "P603", "P604", "P605", "P606", "P607", "PA00",
        "P609", "P610", "P611", "P612", "P613", "P614", "P615", "PA08"
    };
    static const char * addr_pins[14] = {
        "P112", "P300", "P301", "P302", "P303", "P304", "P305",
        "P306", "P307", "P308", "P309", "P310", "P311", "P312"
    };
    uint32_t n = 0;
    for (int i = 0; i < 16 && n < cap; i++, n++) {
        out[n].signal = "DATA"; out[n].pin = data_pins[i];
        out[n].func = BIND_BUS_OUT;
    }
    for (int i = 0; i < 14 && n < cap; i++, n++) {
        out[n].signal = "ADDR"; out[n].pin = addr_pins[i];
        out[n].func = BIND_BUS_IN;
    }
    if (n < cap) { out[n].signal = "RD"; out[n].pin = "PA01";
                   out[n].func = BIND_IRQ_IN; n++; }
    if (n < cap) { out[n].signal = "SECTOR"; out[n].pin = "P206";
                   out[n].func = BIND_GPT_OUT; n++; }
    if (n < cap) { out[n].signal = "NOTIFY"; out[n].pin = "P509";
                   out[n].func = BIND_GPIO_OUT; n++; }
    if (n < cap) { out[n].signal = "HC_RESP"; out[n].pin = "P510";
                   out[n].func = BIND_GPIO_OUT; n++; }
    if (n < cap) { out[n].signal = "HC_REQ"; out[n].pin = "P001";
                   out[n].func = BIND_IRQ_IN; n++; }
    return n;
}

static const pin_cap_t * find_pin(const pin_cap_t * b, uint32_t n,
                                  const char * pin)
{
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(b[i].pin, pin) == 0) return &b[i];
    return NULL;
}

uint32_t sv_check_bindings(const binding_t * binds, uint32_t n_binds,
                           const pin_cap_t * board, uint32_t n_board,
                           uint32_t data_width, uint32_t addr_width,
                           vf_t * out, uint32_t out_cap,
                           sv_summary_t * summary)
{
    sv_summary_t local_sum;
    if (summary == NULL) summary = &local_sum;
    memset(summary, 0, sizeof(*summary));
    vf_ctx_t c = { out, out_cap, 0, summary };

    uint32_t n_data = 0, n_addr = 0;
    for (uint32_t i = 0; i < n_binds; i++) {
        const binding_t * b = &binds[i];
        const pin_cap_t * pc = find_pin(board, n_board, b->pin);
        if (pc == NULL || !pc->routed) {
            emit(&c, "V-205", VF_ERROR, UINT32_MAX,
                 "signal %s: pin %s is not routed to any connector",
                 b->signal, b->pin);
            continue;
        }
        /* 二重割当 */
        for (uint32_t j = 0; j < i; j++) {
            if (strcmp(binds[j].pin, b->pin) == 0)
                emit(&c, "V-205", VF_ERROR, UINT32_MAX,
                     "pin %s assigned twice (%s and %s)",
                     b->pin, binds[j].signal, b->signal);
        }
        /* 機能能力 */
        if (b->func == BIND_IRQ_IN) {
            if (pc->icu == 0)
                emit(&c, "V-205", VF_ERROR, UINT32_MAX,
                     "signal %s: pin %s cannot take an ICU interrupt",
                     b->signal, b->pin);
            else if (pc->icu < 0)
                emit(&c, "V-205", VF_WARNING, UINT32_MAX,
                     "signal %s: ICU capability of pin %s is UNCONFIRMED "
                     "(U-T4) -- not passed, to be settled at FSP build",
                     b->signal, b->pin);
        }
        if (b->func == BIND_GPT_OUT) {
            if (pc->gtioc == 0)
                emit(&c, "V-205", VF_ERROR, UINT32_MAX,
                     "signal %s: pin %s cannot be a GPT hardware output",
                     b->signal, b->pin);
            else if (pc->gtioc < 0)
                emit(&c, "V-205", VF_WARNING, UINT32_MAX,
                     "signal %s: GTIOC capability of pin %s is "
                     "UNCONFIRMED -- documented fallback is GPT "
                     "interrupt + GPIO toggle",
                     b->signal, b->pin);
        }
        if (b->func == BIND_BUS_OUT) n_data++;
        if (b->func == BIND_BUS_IN) n_addr++;
    }
    if (n_data != data_width)
        emit(&c, "V-205", VF_ERROR, UINT32_MAX,
             "DATA width mismatch: %u pins bound, profile requires %u",
             n_data, data_width);
    if (n_addr != addr_width)
        emit(&c, "V-205", VF_ERROR, UINT32_MAX,
             "ADDR width mismatch: %u pins bound, profile requires %u",
             n_addr, addr_width);
    return c.n;
}
