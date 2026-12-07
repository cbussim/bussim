/*
 * ra8d_ether_glue.c - FSP 側グルー（段階5接続の実装）
 *
 * 役割：イーサネット受信 → ra8d_sim_app へフレームを渡す／
 * 確定（COMMITTED）で記述子変換と領域登録を行い sim_app へ
 * 表を参照渡しする／START 受理で実行を開始する／STOP 受理で
 * sim_app_stop を呼ぶ／完了後に EXECLOG をセッションの
 * 送信元へだけ送出する。
 *
 * 時刻単位の変換（本ファイルの責務）：
 *  ワイヤと PC 側の時刻は µs、RA8D のエンジン時刻は GPT
 *  カウント（PCLKD 120 MHz 前提で 1 µs = 120 カウント）。
 *  ・投入時：確定したイベント表の time（ABS／REL／WAIT_TIME）
 *    と、BRANCH の TIME_GE 条件値を ×GLUE_COUNTS_PER_US する。
 *    対象は装置側の作業バッファであり、ワイヤの CRC 検証は
 *    変換前に完了している。PC 側の原表には影響しない。
 *  ・回収時：実行記録の時刻を app_emit_execlog2 の time_div
 *    で µs へ戻す。
 *
 * 接続規律（stage5-fsp-connection-spec）：
 *  - セッションと EXECLOG の送出先はアプリ核が送信元
 *    トークンで固定する。グルーはそれを変えない
 *  - 実行中のフレームはアプリ核が状態不変で拒否する
 *    （STOP のみ例外で受理される）。グルーは拒否を理由に
 *    初期化や停止を行わない
 *  - 表の受け渡しは sim_app_load_table による参照渡し
 *    （イベント配列はコピーしない）
 *  - START 受理時刻は sim_app_note_accept で記録し、
 *    実行開始までの遅延を sim_app_start_delay で測る
 *  - sim_record_sink は本ファイルが強い定義を提供する：
 *    ストリームされた記録を数え、送出時にエンジン側の
 *    総件数と突き合わせて欠落を検出する。送出そのものは
 *    エンジンの記録（正本）から行う
 *
 * 媒体依存（プラットフォーム側が提供する）：
 *  glue_udp_send … セッション送信元へだけ送る UDP 送信
 *  glue_last_peer_token … 直近に受信した送信元のトークン
 *  glue_now_counts … バックエンドと同一時計の現在カウント
 */
#ifdef RA8D_FSP_GLUE   /* FSP プロジェクト／結合試験でのみ有効化する */

#include "ra8d_sim_app.h"
#include "ra8d_ether_glue.h"
#include "template_compose.h"
#include "../../fw-ra8d-backend/backend_ra8d.h"
#include "../../fw-ra8d-backend/sim_app.h"
#include "../../fw-engine/engine.h"
#include "../../fw-engine/provider_template.h"
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"

#define GLUE_COUNTS_PER_US 120u   /* PCLKD 120 MHz 前提 */

/* glue_prime_peer の弱い既定：実機ではシム（ra8d_udp_shim.c）の
 * 強い定義が優先される。ホスト結合試験のリンクではこちらが
 * 使われる（何もしない） */
__attribute__((weak)) void glue_prime_peer(void) {}

/* 中断した転送のステージングを自律失効させる無受信時間（µs）。
 * 実装上の選択値であり、プロトコルや仕様の値ではない (C-2)。
 * 試験では短い値に差し替えられる */
#ifndef GLUE_STAGING_TIMEOUT_US
#define GLUE_STAGING_TIMEOUT_US 10000000u   /* 10 秒 */
#endif

/* 静的配置（メモリ配置案A：内部 SRAM）
 *  イベント表 6,400件×56B = 358,400 B
 *  語バッファ 32,768語×2B = 65,536 B（装置側上限） */
static ev_t     s_ev_storage[6400];
static uint16_t s_word_storage[32768];
static ra8d_sim_app_t s_app;
static int      s_running;        /* エンジン実行中 */
static int      s_table_loaded;   /* sim_app へ表を渡し済み */
static int      s_execlog_pending;
static uint64_t s_last_rx_counts; /* セッション peer の最終受信 */
static int      s_last_rx_valid;

/* 記述子変換の作業領域（実体は構築器と統合層が参照する） */
static seq_desc_t    s_descs[ENGINE_MAX_SEQ];
static region_desc_t s_regions[ENGINE_MAX_REGION];

/* テンプレート方式の構成状態（template_compose が使う） */
static provider_template_t s_provider;
static int                 s_tier3_mode;   /* 集計フレームの記録方式の別 */
static event_source_t      s_template_source;
static uint8_t             s_skip_bits[400];   /* ベース 3,200 通分 */

/* sim_record_sink の収集状態（record_task が書く。単一書手） */
static volatile uint32_t s_sink_count;
static uint32_t s_sink_wait;
static volatile int      s_sink_diverged;   /* 送出時の不一致記録 */

/* glue 状態の直列化（v3）：受信経路（glue_rx_frame）と周期経路
 * （glue_poll）が s_app と送出まわりの状態を共有するため、両者を
 * 同一ミューテックスで直列化する。sim_app 側のエンジンロックと
 * 重なる区間では、本ロック → エンジンロックの順で統一する */
static StaticSemaphore_t s_glue_lock_buf;
static SemaphoreHandle_t s_glue_lock;

static void glue_lock(void)
{
    if (s_glue_lock != NULL)
        (void) xSemaphoreTake(s_glue_lock, portMAX_DELAY);
}

static void glue_unlock(void)
{
    if (s_glue_lock != NULL)
        (void) xSemaphoreGive(s_glue_lock);
}

void sim_record_sink(const exec_log_t * rec)
{
    (void) rec;
    s_sink_count++;
}

void glue_status(glue_status_t * out)
{
    out->running = s_running;
    out->table_loaded = s_table_loaded;
    out->sink_records = s_sink_count;
    out->sink_diverged = s_sink_diverged;
    out->start_delay = sim_app_start_delay();
}

static int glue_emit(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void)ctx;
    return glue_udp_send(frame, len);
}

/* 確定した表をエンジン形へ変換し、領域を登録して渡す。
 * 時刻は GPT カウントへ換算する（本ファイル冒頭の規律） */
static int glue_convert_and_load(void)
{
    uint32_t n = tb_seq_count(&s_app.tb);
    if (n == 0 || n > ENGINE_MAX_SEQ) return -1;
    const seq_desc_t * td = tb_descs(&s_app.tb);
    memcpy(s_descs, td, sizeof(seq_desc_t) * n);

    /* イベント時刻の換算：記述子の区画ごとに走査する。
     * tb の記述子は events = NULL で渡される規律であり
     * （table_builder.c）、実行側が tb_seq_events で差す */
    for (uint32_t d = 0; d < n; d++) {
        uint32_t cnt = 0;
        const ev_t * evs = tb_seq_events(&s_app.tb, d, &cnt);
        s_descs[d].events = evs;
        /* tb のイベントは ev_buf 内の連続区画。ポインタが
         * 作業バッファ内であることを前提に直接書き換える */
        ev_t * mut = (ev_t *) evs;
        for (uint32_t i = 0; i < cnt; i++) {
            mut[i].time *= GLUE_COUNTS_PER_US;
            if (mut[i].action == EV_BRANCH &&
                mut[i].cond == COND_TIME_GE)
                mut[i].cond_val *= GLUE_COUNTS_PER_US;
        }
    }

    /* テンプレート方式：差分列が含まれていれば供給元を構成し、
     * 3 段階記録の上限を sim_app へ設定する。対象でない表では
     * 従来方式（全件記録）に戻す。 */
    {
        uint32_t loaded0 = 0;
        const uint16_t * words0 = NULL;
        uint32_t nreg = tb_region_count(&s_app.tb);
        for (uint32_t r = 0; r < nreg; r++) {
            if (tb_region_id(&s_app.tb, r) == 0) {
                words0 = tb_region_words(&s_app.tb, r, &loaded0);
                break;
            }
        }
        uint32_t cap3 = 0;
        int tc = template_compose(s_descs, &n,
                                   (uint16_t *) words0, loaded0,
                                   &s_provider, &s_template_source,
                                   s_skip_bits, sizeof(s_skip_bits),
                                   &cap3);
        if (tc < 0) return -4;
        sim_app_set_log_tier3(tc == 1 ? cap3 : SIM_APP_LOG_TIER3_OFF);
        s_tier3_mode = (tc == 1) ? 1 : 0;
    }

    uint32_t nr = tb_region_count(&s_app.tb);
    if (nr > ENGINE_MAX_REGION) return -2;
    for (uint32_t r = 0; r < nr; r++) {
        uint32_t loaded = 0;
        const uint16_t * words = tb_region_words(&s_app.tb, r, &loaded);
        uint16_t id = tb_region_id(&s_app.tb, r);
        uint32_t cap = tb_region_capacity(&s_app.tb, r);
        backend_ra8d_region_define(id, (uint16_t *) words, cap);
        backend_ra8d_region_set_loaded(id, loaded);
        s_regions[r].id = id;
        s_regions[r].capacity_words = cap;
        s_regions[r].loaded_words = loaded;
        s_regions[r].generation = tb_region_generation(&s_app.tb, r);
        s_regions[r].owner_seq = -1;
    }
    return sim_app_load_table(s_descs, n, s_regions, nr);
}

int glue_session_peer(uint32_t * token_out)
{
    if (!s_app.session_active) return 0;
    if (token_out != NULL) *token_out = s_app.session_peer;
    return 1;
}

/* イーサ受信経路から呼ばれる（1データグラム＝1フレーム） */
void glue_rx_frame(const uint8_t * frame, uint32_t len)
{
    glue_lock();
    if (s_execlog_pending) {
        /* the previous run is not reported yet: leave all state unchanged */
        glue_unlock();
        return;
    }
    app_event_t ev = app_feed_from(&s_app, glue_last_peer_token(),
                                   frame, len);
    /* ステージング失効の起点：セッション peer 本人のフレーム
     * だけが受信時刻を更新する (C-2) */
    if (ev != APP_EV_WRONG_PEER) {
        s_last_rx_counts = glue_now_counts();
        s_last_rx_valid = 1;
    }
    switch (ev) {
    case APP_EV_COMMITTED:
        /* GL-04: 変換・ロードの成否をそのまま保持する。失敗時
         * は残留状態を破棄する（古い登録で START しない） */
        s_table_loaded = (glue_convert_and_load() == 0) ? 1 : 0;
        if (!s_table_loaded) {
            app_session_close(&s_app);
            s_last_rx_valid = 0;
        }
        break;
    case APP_EV_STARTED:
        sim_app_note_accept(glue_now_counts());
        if (s_table_loaded && sim_app_start(glue_now_counts()) == 0) {
            s_running = 1;
            /* 戻りバーストの先頭が未解決アドレスへの初回送信と
             * して消費されないよう、相手のアドレス解決を実行中
             * に先行させる */
            glue_prime_peer();
        } else {
            /* GL-04: ロード無し・開始失敗時はセッションを閉じて
             * 復旧する（app 側 started と実態の食い違いを残さない） */
            s_running = 0;
            s_table_loaded = 0;
            s_last_rx_valid = 0;
            app_session_close(&s_app);
        }
        break;
    case APP_EV_STOPPED:
        if (s_running) {
            sim_app_stop();
            s_running = 0;
            s_execlog_pending = 1;   /* 部分記録も回収対象とする */
        } else {
            (void) app_expire_staging(&s_app);
            app_session_close(&s_app);
            s_table_loaded = 0;
            s_last_rx_valid = 0;
        }
        break;
    case APP_EV_REJECTED:
        /* セッション送信元自身の検証失敗。実行はしていない
         * ので、ステージングを破棄して次の受付に備える */
        if (!s_running) {
            app_session_close(&s_app);
            s_table_loaded = 0;
            s_last_rx_valid = 0;
        }
        break;
    case APP_EV_WRONG_PEER:
    case APP_EV_BUSY:
        /* 状態不変の拒否。何もしない（実行は継続する） */
        break;
    default:
        break;
    }
    glue_unlock();
}

/* メインループから周期的に呼ばれる */
void glue_poll(void)
{
    glue_lock();
    /* C-2: 中断した転送のステージングは、無受信が続いたら
     * 自律的に失効させる。失効の仕組みが無いと、残った
     * RECEIVING 状態が次の BEGIN をセッション閉鎖の引き金
     * として消費し、再送が「1回目は無反応」になる。
     * 判定は構築器の状態（RECEIVING／ERROR）と未開始である
     * ことを条件にする（v3）。セッション固定だけが解けた
     * 不整合状態（session_active=0 かつ RECEIVING）でも
     * 失効できるようにするためで、確定済み・開始済みの
     * ステージングは対象にならない */
    {
        uint64_t now = glue_now_counts();
        uint64_t elapsed;
        if (now >= s_last_rx_counts) {
            elapsed = now - s_last_rx_counts;
        } else if (s_last_rx_counts - now < 0x80000000ULL) {
            elapsed = 0;   /* わずかな逆転はノイズとして扱う */
        } else {
            /* ホスト側カウンタ（32bit）の折り返し */
            elapsed = (uint64_t) ((uint32_t) now -
                                  (uint32_t) s_last_rx_counts);
        }
        if (s_last_rx_valid && !s_running && !s_app.started &&
            (s_app.tb.state == TB_ST_RECEIVING ||
             s_app.tb.state == TB_ST_ERROR) &&
            elapsed >= (uint64_t) GLUE_STAGING_TIMEOUT_US *
                           GLUE_COUNTS_PER_US) {
            (void) app_force_reset(&s_app);
            s_table_loaded = 0;   /* GL-04: 失効経路でも残さない */
            s_last_rx_valid = 0;
        }
    }
    if (s_running && !sim_app_is_running()) {
        s_running = 0;
        s_execlog_pending = 1;
    }
    if (s_execlog_pending) {
        engine_t * eng = sim_app_engine();
        if (eng != NULL) {
            /* A-3: 記録が容量を超えていたら、件数が一致して
             * 見えても完全な記録ではない。乖離として扱い、
             * 「8,192件で完全」と誤認させない */
            {
                engine_stats_t es;
                engine_stats(eng, &es);
                if (es.log_overflow) s_sink_diverged = 1;
            }
            /* ストリーム収集と正本の突合せ（欠落の識別）。
             * 記録タスクは非同期に流すため、実行完了の時点で
             * まだ追いついていないことがある。最終件数は
             * 確定しているので、追いつくまで待ち、上限を
             * 超えたら本当の欠落として乖離を立てる */
            if (s_sink_count != engine_log_count(eng)) {
                if (++s_sink_wait < 50) { glue_unlock(); return; }
                s_sink_diverged = 1;
            }
            /* 送出区間の直列化（監査 P-2 の修正の一部）：
             * 正本を読む間、記録の再生成（load_table）・停止
             * （engine_stop）と重ならないようにする。STOP 後に
             * 記録が確定していること自体は、sim_app_stop の
             * ゲート＋step 完了待ちが保証する（本ロックは
             * 実行中の step を止めるものではない） */
            sim_app_engine_lock();
            (void) app_emit_execlog3(&s_app, eng, glue_emit, NULL, 1,
                                     GLUE_COUNTS_PER_US, 1);
            (void) app_emit_logsummary(&s_app, eng, glue_emit, NULL,
                                        GLUE_COUNTS_PER_US,
                                        s_tier3_mode);
            sim_app_engine_unlock();
        }
        s_execlog_pending = 0;
        s_table_loaded = 0;
        s_last_rx_valid = 0;
        s_sink_count = 0;
        s_sink_wait = 0;
        app_session_close(&s_app);
    }
    glue_unlock();
}

void glue_init(void)
{
    s_glue_lock = xSemaphoreCreateMutexStatic(&s_glue_lock_buf);
    app_init(&s_app, s_ev_storage, 6400, s_word_storage, 32768);
    s_running = 0;
    s_table_loaded = 0;
    s_execlog_pending = 0;
    s_sink_wait = 0;
    s_sink_count = 0;
    s_sink_diverged = 0;
    s_last_rx_valid = 0;
}

#endif /* RA8D_FSP_GLUE */
