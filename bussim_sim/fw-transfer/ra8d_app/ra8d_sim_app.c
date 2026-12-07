#include "ra8d_sim_app.h"
#include <string.h>

/* app_init が再初期化に使うため、バッファ参照を保持する */
static ev_t * s_ev_storage;
static uint32_t s_ev_cap;
static uint16_t * s_word_storage;
static uint32_t s_word_cap;

void app_init(ra8d_sim_app_t * app, ev_t * ev_storage, uint32_t ev_cap,
              uint16_t * word_storage, uint32_t word_cap)
{
    s_ev_storage = ev_storage;
    s_ev_cap = ev_cap;
    s_word_storage = word_storage;
    s_word_cap = word_cap;
    memset(app, 0, sizeof(*app));
    tb_init(&app->tb, ev_storage, ev_cap, word_storage, word_cap);
    app->last_result = TB_OK;
}

static void app_reset_builder(ra8d_sim_app_t * app)
{
    uint32_t wp = app->wrong_peer_frames;
    uint32_t bz = app->busy_frames;
    memset(app, 0, sizeof(*app));
    tb_init(&app->tb, s_ev_storage, s_ev_cap, s_word_storage, s_word_cap);
    app->last_result = TB_OK;
    app->wrong_peer_frames = wp;
    app->busy_frames = bz;
}

void app_session_close(ra8d_sim_app_t * app)
{
    app_reset_builder(app);
}

int app_expire_staging(ra8d_sim_app_t * app)
{
    if (app->started || (!app->session_active && app->tb.state == TB_ST_IDLE)) return 0;
    app_reset_builder(app);
    return 1;
}

int app_force_reset(ra8d_sim_app_t * app)
{
    app_reset_builder(app);
    return 1;
}

app_event_t app_feed_from(ra8d_sim_app_t * app, uint32_t peer,
                          const uint8_t * frame, uint32_t len)
{
    if (len < 3u) { app->last_result = TB_ERR_FRAME; return APP_EV_REJECTED; }
    uint8_t type = frame[2];

    /* セッション固定：別 peer は状態に触れずに拒否 */
    if (app->session_active && peer != app->session_peer) {
        app->wrong_peer_frames++;
        return APP_EV_WRONG_PEER;
    }
    /* STOP は実行中でも受理する唯一のフレーム。セッション
     * peer の照合は上の WRONG_PEER 判定で済んでいる。
     * 構築器には渡さない（tb は STOP を扱わない）が、受理の前に
     * フレーム検証（同期・長さ・CRC16）だけは通す (A-5)。
     * 検証に失敗した STOP は実行を止めない */
    if (type == SEQ_TYPE_STOP) {
        uint8_t vtype; const uint8_t * vpayload; uint32_t vplen, vconsumed;
        if (seq_frame_parse(frame, len, &vtype, &vpayload,
                            &vplen, &vconsumed) != SEQ_OK) {
            app->last_result = TB_ERR_FRAME;
            return APP_EV_REJECTED;
        }
        if (app->started) {
            app->started = 0;
            return APP_EV_STOPPED;
        }
        if (app->session_active) return APP_EV_STOPPED;  /* ステージング側 */
        return APP_EV_NONE;
    }
    /* 実行中：同一 peer の追加フレームも状態を変えない */
    if (app->started) {
        app->busy_frames++;
        return APP_EV_BUSY;
    }
    /* セッション開始：SEQ BEGIN で peer を固定する */
    if (!app->session_active && type == SEQ_TYPE_SEQ && len >= 6u &&
        frame[5] == SEQ_SUB_BEGIN) {
        app->session_peer = peer;
        app->session_active = 1;
    }

    app->frames++;
    tb_result_t r = tb_frame(&app->tb, frame, len);
    app->last_result = r;
    if (r == TB_COMMITTED) return APP_EV_COMMITTED;
    if (r == TB_OK && type == SEQ_TYPE_START) {
        app->started = 1;
        return APP_EV_STARTED;
    }
    if (r != TB_OK) return APP_EV_REJECTED;
    return APP_EV_NONE;
}

app_event_t app_feed(ra8d_sim_app_t * app, const uint8_t * frame,
                     uint32_t len)
{
    return app_feed_from(app, 0u, frame, len);
}

uint32_t app_emit_execlog(ra8d_sim_app_t * app, engine_t * eng,
                          app_emit_t emit, void * ctx, int terminate)
{
    return app_emit_execlog2(app, eng, emit, ctx, terminate, 1u);
}

uint32_t app_emit_execlog2(ra8d_sim_app_t * app, engine_t * eng,
                           app_emit_t emit, void * ctx, int terminate,
                           uint32_t time_div)
{
    return app_emit_execlog3(app, eng, emit, ctx, terminate, time_div, 0);
}

uint32_t app_emit_execlog3(ra8d_sim_app_t * app, engine_t * eng,
                           app_emit_t emit, void * ctx, int terminate,
                           uint32_t time_div, int repeat_first)
{
    (void)app;
    if (time_div == 0) time_div = 1;
    /* EXECLOG フレーム組立バッファ。CPU が組み立て、送信 API が
     * CPU コピーで読み出すだけで DMA には渡らないため、DTCM
     * （.dtcm_bss、BSP 起動時にゼロ初期化）に置く（r10） */
    static uint8_t fbuf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD]
        __attribute__((section(".dtcm_bss")));
    static uint8_t fbuf_first[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD]
        __attribute__((section(".dtcm_bss")));
    static uint8_t payload[SEQ_MAX_PAYLOAD];
    uint32_t idx = 0, total = engine_log_count(eng);
    uint32_t first_len = 0;
    while (idx < total) {
        uint32_t cnt = total - idx;
        if (cnt > SEQ_LOG_MAX_RECS) cnt = SEQ_LOG_MAX_RECS;
        seq_put_u32(payload + 0, idx);
        seq_put_u16(payload + 4, (uint16_t)cnt);
        for (uint32_t i = 0; i < cnt; i++) {
            const exec_log_t * rec = engine_log(eng, idx + i);
            if (time_div == 1) {
                seq_logrec_pack(rec, payload + 6 + i * SEQ_LOGREC_SIZE);
            } else {
                exec_log_t scaled = *rec;
                scaled.scheduled /= time_div;
                scaled.executed  /= time_div;
                scaled.delay     /= time_div;
                seq_logrec_pack(&scaled, payload + 6 + i * SEQ_LOGREC_SIZE);
            }
        }
        uint32_t fl = seq_frame_build(fbuf, sizeof(fbuf), SEQ_TYPE_EXECLOG,
                                      payload, 6u + cnt * SEQ_LOGREC_SIZE);
        if (fl == 0 || emit(ctx, fbuf, fl) != 0) break;
        if (repeat_first && idx == 0) {
            memcpy(fbuf_first, fbuf, fl);
            first_len = fl;
        }
        idx += cnt;
    }
    if (terminate) {
        seq_put_u32(payload + 0, total);
        seq_put_u16(payload + 4, 0u);
        uint32_t fl = seq_frame_build(fbuf, sizeof(fbuf), SEQ_TYPE_EXECLOG,
                                      payload, 6u);
        if (fl != 0) (void)emit(ctx, fbuf, fl);
    }
    /* 先頭フレームの再送（宣言はヘッダ側）。全チャンクの送出が
     * 成功した場合に限る。失敗時は従来どおり打ち切る */
    if (repeat_first && idx >= total && first_len != 0) {
        (void)emit(ctx, fbuf_first, first_len);
    }
    return total;
}

uint32_t app_emit_logsummary(ra8d_sim_app_t * app, engine_t * eng,
                             app_emit_t emit, void * ctx,
                             uint32_t time_div, int tier3_mode)
{
    (void)app;
    if (time_div == 0) time_div = 1;
    engine_log_summary_t sm;
    engine_log_summary(eng, &sm);
    if (time_div != 1) {
        sm.max_delay = sm.max_delay / (int64_t)time_div;
        sm.max_delay_time /= time_div;
        sm.first_abnormal_time /= time_div;
        sm.last_abnormal_time /= time_div;
    }
    /* 集計フレームは小さいため、組立は局所バッファで足りる。
     * emit は同期的に読み出す（glue／shim の送信契約） */
    uint8_t payload[SEQ_LOGSUM_SIZE];
    uint8_t fbuf[SEQ_LOGSUM_SIZE + SEQ_FRAME_OVERHEAD];
    seq_logsum_pack(&sm, tier3_mode, payload);
    uint32_t fl = seq_frame_build(fbuf, sizeof(fbuf), SEQ_TYPE_LOGSUM,
                                  payload, SEQ_LOGSUM_SIZE);
    if (fl == 0 || emit(ctx, fbuf, fl) != 0) return 0;
    return 1;
}
