/*
 * engine.c -- 汎用バス通信シミュレータ 実行エンジン（最小形）
 * 設計根拠は simulator-architecture.md。コメント内の § は同書の節。
 */
#include "engine.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum {
    SEQ_READY = 0, SEQ_WAIT_TIME, SEQ_WAIT_SERVED, SEQ_WAIT_SYNC,
    SEQ_WAIT_DATA, SEQ_WAIT_PRESENT, SEQ_DONE, SEQ_FAULT
};

typedef struct
{
    const seq_desc_t *desc;
    uint32_t pc;
    int      state;
    uint64_t avail;         /* 現イベントの予定（論理時刻） */
    uint64_t anchor;        /* Abs 時刻の原点（このシーケンスの開始時刻） */
    uint64_t wake;          /* WAIT_TIME の起床時刻 */
    uint64_t served_target; /* WAIT_SERVED の目標（累積） */
    int      barrier_idx;   /* WAIT_SYNC 先 */
    uint64_t executed;
    uint32_t no_progress;
    uint64_t last_time;
    uint64_t last_served;
    int      loop_pc;
    int64_t  loop_remain;
    bool     underrun_logged;
    bool     present_contended; /* 調停待ちを経た PRESENT か */
    int32_t  armed_pc;          /* アーミング済みのイベント位置（-1 = 無し） */
    uint64_t armed_served_base; /* アーミング時点の累積読取数。
                                 * present_base を持たないバック
                                 * エンドでのみ完了判定の基準に使う */
    /* 供給元方式（desc->source != NULL）専用：取り込み済みの現イベント。
     * cur_state: 0 = 未取得、1 = 取得済み、2 = 終端到達。
     * テーブル方式では使わない（pc が配列位置そのもの）。 */
    ev_t     cur;
    uint8_t  cur_state;
    bool     wait_src;          /* SEQ_WAIT_DATA の原因が供給待ちか */
} seq_rt_t;

typedef struct
{
    const barrier_desc_t *desc;
    uint32_t arrived;       /* 参加者ビット（seq 添字） */
    bool     broken;
    uint8_t  break_result;
    bool     has_arrival;
    uint64_t first_arrival;
} barrier_rt_t;

typedef struct
{
    region_desc_t d;
    bool     locked;
    uint32_t lock_off, lock_len;
} region_rt_t;

typedef struct
{
    bool     active;
    int      seq_idx;      /* 動的提示（応答）では -1 */
    uint16_t region;
    uint32_t offset, length;
    uint64_t served_base;
    bool     from_resp;
    uint32_t resp_ev_id;
} present_rt_t;

/* 動的提示キュー（要求・応答用） */
typedef struct
{
    uint16_t region;
    uint32_t offset, length;
    uint64_t at;
    uint32_t ev_id;
    bool     waited;       /* 期限時にバスが塞がっていた */
} resp_entry_t;

struct engine_s
{
    backend_t backend;
    seq_rt_t     seqs[ENGINE_MAX_SEQ];
    uint32_t     n_seqs;
    barrier_rt_t barriers[ENGINE_MAX_BARRIER];
    uint32_t     n_barriers;
    region_rt_t  regions[ENGINE_MAX_REGION];
    uint32_t     n_regions;
    present_rt_t present;
    resp_entry_t resp_q[ENGINE_RESP_QUEUE];
    uint32_t     resp_head, resp_tail, resp_count;
    exec_log_t   logbuf[ENGINE_LOG_MAX];
    uint32_t     log_count;
    bool         log_overflow;
    engine_log_summary_t log_agg;   /* 全件についての集計（常時維持） */
    bool         log_tier3;         /* 3 段階記録が有効か */
    uint32_t     log_abnormal_cap;  /* ピーク外異常の詳細上限 */
    uint64_t     total_executed;
    uint64_t     prev_served;
    uint64_t     late_tol;      /* 期限超過と記録する遅延の許容 */
    uint64_t     arm_lead;      /* アーミングの先行幅（0 = 無効） */
    bool         started;
    bool         src_error;     /* 供給元が EVSRC_ERROR を返した */
    char         errors[512];
};

/* ---------------- 小物 ---------------- */

static int find_seq(engine_t *e, uint8_t seq_id)
{
    for (uint32_t i = 0; i < e->n_seqs; i++)
        if (e->seqs[i].desc->seq_id == seq_id) return (int) i;
    return -1;
}

static int find_region(engine_t *e, uint16_t region)
{
    for (uint32_t i = 0; i < e->n_regions; i++)
        if (e->regions[i].d.id == region) return (int) i;
    return -1;
}

static int find_barrier(engine_t *e, uint32_t barrier_id)
{
    for (uint32_t i = 0; i < e->n_barriers; i++)
        if (e->barriers[i].desc->id == barrier_id) return (int) i;
    return -1;
}

/* 記録の集計と詳細格納（受動的：実行は止めない）。
 * 集計は全件について常時維持する。詳細の格納先の決定：
 *  - 従来方式（log_tier3 無効）：全件を容量まで格納する。
 *  - 3 段階（有効）：ピーク区間は全点、ピーク外は異常のみ
 *    （上限つき）。上限超過分は欠落として数え、隠さない。 */
static void log_store(engine_t *e, const exec_log_t *rec, int in_peak)
{
    engine_log_summary_t *a = &e->log_agg;
    a->total++;
    if (rec->result < 10) a->per_result[rec->result]++;
    int abnormal = (rec->result != RES_OK);
    if (abnormal)
    {
        a->abnormal_total++;
        if (rec->result < 10) a->abnormal_per_result[rec->result]++;
        if (a->abnormal_total == 1) a->first_abnormal_time = rec->executed;
        a->last_abnormal_time = rec->executed;
        if (rec->delay > a->max_delay)
        {
            a->max_delay = rec->delay;
            a->max_delay_ev_id = rec->ev_id;
            a->max_delay_time = rec->executed;
        }
    }

    int store;
    if (!e->log_tier3)   store = 1;
    else if (in_peak)    store = 1;
    else if (abnormal)   store = a->abnormal_detail_recorded < e->log_abnormal_cap;
    else                 store = 0;

    if (store && e->log_count < ENGINE_LOG_MAX)
    {
        e->logbuf[e->log_count++] = *rec;
        if (in_peak)
        {
            a->peak_detail_recorded++;
            if (abnormal) a->abnormal_detail_in_peak++;
        }
        else if (abnormal) a->abnormal_detail_recorded++;
    }
    else if (abnormal)
    {
        a->abnormal_detail_dropped++;
        a->detail_overflow = true;
        e->log_overflow = true;
    }
    else if (store)  /* ピーク詳細が容量超過（想定外の事態として明示） */
    {
        a->detail_overflow = true;
        e->log_overflow = true;
    }
}

static void log_rec(engine_t *e, const seq_rt_t *s, const ev_t *ev,
                    uint8_t result, uint64_t scheduled, uint64_t executed)
{
    exec_log_t r;
    r.ev_id = ev->ev_id;
    r.seq_id = s->desc->seq_id;
    r.action = ev->action;
    r.result = result;
    r.scheduled = scheduled;
    r.executed = executed;
    r.delay = (int64_t) executed - (int64_t) scheduled;
    r.src_ref = ev->src_ref;
    r.prov = ev->prov;
    r.flags = (ev->flags & EV_FLAG_PEAK_WINDOW) ? LOG_FLAG_PEAK_WINDOW : 0;
    log_store(e, &r, (ev->flags & EV_FLAG_PEAK_WINDOW) != 0);
}

static const ev_t *cur_ev(const seq_rt_t *s)
{
    if (s->desc->source != NULL)
        return s->cur_state == 1 ? &s->cur : NULL;
    if (s->pc >= s->desc->n_events) return NULL;
    return &s->desc->events[s->pc];
}

/* 供給元から次イベントを取り込む（供給元方式専用）。
 * 戻り値：1 = 取得した、0 = 終端、-1 = 供給待ち、-2 = 異常。
 * 取り込みは開始時・advance 時・供給待ちの再試行時だけに行い、
 * cur_ev() の中では行わない（調停の走査中に状態が変わらないため）。 */
static int src_fetch(engine_t *e, seq_rt_t *s)
{
    ev_t ev;
    evsrc_status_t st = s->desc->source->next(s->desc->source->ctx, &ev);
    if (st == EVSRC_ERROR) e->src_error = true;
    if (st == EVSRC_READY)
    {
        s->cur = ev;
        s->cur_state = 1;
        s->wait_src = false;
        return 1;
    }
    if (st == EVSRC_END)   { s->cur_state = 2; s->wait_src = false; return 0; }
    if (st == EVSRC_WAIT)  { s->cur_state = 0; s->wait_src = true;  return -1; }
    s->cur_state = 0;
    s->wait_src = false;
    return -2;
}

/* pc 移動後の予定時刻を計算する。from は直前イベントの完了時刻 */
static void compute_avail(seq_rt_t *s, uint64_t from)
{
    const ev_t *ev = cur_ev(s);
    if (ev == NULL) return;
    if (ev->time_kind == TK_ABS)       s->avail = s->anchor + ev->time;
    else if (ev->time_kind == TK_REL)  s->avail = from + ev->time;
    else                               s->avail = from;
}

/* ---------------- シーケンス終了・異常 ---------------- */

static void break_barrier(engine_t *e, int bidx, uint8_t result);

/* シーケンスが抜ける（END/FAULT）とき：到着者が待っている参加中
 * バリアを破綻させる（§4.4）。到着がまだ無いバリアは、残りの参加者の
 * タイムアウト／循環待ち検出に委ねる。完了済みバリア（has_arrival が
 * 解かれている）は対象外。 */
static void on_seq_exit(engine_t *e, int sidx)
{
    for (uint32_t b = 0; b < e->n_barriers; b++)
    {
        barrier_rt_t *br = &e->barriers[b];
        if (br->broken || !br->has_arrival) continue;
        for (uint32_t p = 0; p < br->desc->n_participants; p++)
        {
            if (find_seq(e, br->desc->participants[p]) == sidx)
            {
                break_barrier(e, (int) b, RES_SYNC_ERROR);
                break;
            }
        }
    }
}

static void fault_seq(engine_t *e, int sidx, uint8_t result, uint64_t now)
{
    seq_rt_t *s = &e->seqs[sidx];
    const ev_t *ev = cur_ev(s);
    if (ev != NULL) log_rec(e, s, ev, result, s->avail, now);
    s->state = SEQ_FAULT;
    on_seq_exit(e, sidx);
}

static void break_barrier(engine_t *e, int bidx, uint8_t result)
{
    barrier_rt_t *br = &e->barriers[bidx];
    if (br->broken) return;
    br->broken = true;
    br->break_result = result;
    uint64_t now = e->backend.now64(e->backend.ctx);
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        seq_rt_t *s = &e->seqs[i];
        if (s->state == SEQ_WAIT_SYNC && s->barrier_idx == bidx)
            fault_seq(e, (int) i, result, now);
    }
    br->arrived = 0;
    br->has_arrival = false;
}

/* ---------------- イベント実行 ---------------- */

/* 供給元方式の advance：現イベントを消費し、次を取り込む */
static void src_advance(engine_t *e, int sidx, uint64_t completion)
{
    seq_rt_t *s = &e->seqs[sidx];
    s->armed_pc = -1;
    s->cur_state = 0;
    s->pc++;                    /* 消費した件数（現イベントの位置） */
    int r = src_fetch(e, s);
    if (r == 1)       { s->state = SEQ_READY; compute_avail(s, completion); }
    else if (r == 0)  { s->state = SEQ_DONE; on_seq_exit(e, sidx); }
    else if (r == -1) { s->state = SEQ_WAIT_DATA; }
    else              { fault_seq(e, sidx, RES_RANGE, completion); }
}

static void advance(engine_t *e, int sidx, uint64_t completion)
{
    seq_rt_t *s = &e->seqs[sidx];
    if (s->desc->source != NULL) { src_advance(e, sidx, completion); return; }
    s->armed_pc = -1;
    s->pc++;
    if (s->pc >= s->desc->n_events)
    {
        s->state = SEQ_DONE;
        on_seq_exit(e, sidx);
        return;
    }
    s->state = SEQ_READY;
    compute_avail(s, completion);
}

/* 予算の会計（§4.5）。true = 継続可 */
static bool budget_account(engine_t *e, int sidx, bool blocked, uint64_t now)
{
    seq_rt_t *s = &e->seqs[sidx];
    s->executed++;
    e->total_executed++;
    uint64_t limit = s->desc->budget_max_events;
    if (limit == 0) limit = 1000000u;
    if (s->executed > limit) { fault_seq(e, sidx, RES_BUDGET, now); return false; }
    uint64_t served = e->backend.served_total(e->backend.ctx);
    if (blocked || now != s->last_time || served != s->last_served)
    {
        s->no_progress = 0;
    }
    else
    {
        uint32_t window = s->desc->progress_window;
        if (window == 0) window = ENGINE_DEFAULT_PROGRESS_WINDOW;
        if (++s->no_progress >= window)
        {
            fault_seq(e, sidx, RES_BUDGET, now);
            return false;
        }
    }
    s->last_time = now;
    s->last_served = served;
    return true;
}

/* 期限超過の判定：予定（avail）からの遅延が許容を超えたら RES_LATE */
static uint8_t ok_or_late(engine_t *e, seq_rt_t *s, uint64_t now)
{
    return (now >= s->avail && (now - s->avail) > e->late_tol)
               ? (uint8_t) RES_LATE : (uint8_t) RES_OK;
}

static void do_present(engine_t *e, int sidx, const ev_t *ev, uint64_t now, bool contended)
{
    seq_rt_t *s = &e->seqs[sidx];
    int ridx = find_region(e, ev->region);
    region_rt_t *r = &e->regions[ridx];
    e->backend.present(e->backend.ctx, ev->region, ev->offset, ev->length);
    /* 実行記録の executed は、信号が実際に始まった時刻とする。
     * タイマ自律開始の提示では、本 step の now は確定処理の時刻
     * でしかなく、信号はそれより前に予定どおり始まっている。
     * バックエンドが実開始時刻を持つ場合はそちらを採る（開始が
     * 遅延している場合は 0 が返り、now にフォールバックする） */
    uint64_t executed = now;
    if (e->backend.present_started_at != NULL)
    {
        uint64_t started = e->backend.present_started_at(e->backend.ctx);
        if (started != 0) executed = started;
    }
    e->present.active = true;
    e->present.from_resp = false;
    e->present.seq_idx = sidx;
    e->present.region = ev->region;
    e->present.offset = ev->offset;
    e->present.length = ev->length;
    /* 完了判定の基準は「提示が実際に始まった時点」の累積読取数
     * （present_base）。アーミング時点の累積（armed_served_base）
     * は、自律開始の提示で開始前に読まれた前提示の残り語を次の
     * 提示の消化に数えてしまい、提示の途中打切りと語の喪失を
     * 招くため、present_base を持つバックエンドでは使わない */
    e->present.served_base = (e->backend.present_base != NULL)
                             ? e->backend.present_base(e->backend.ctx)
                             : ((s->armed_pc == (int32_t) s->pc)
                                ? s->armed_served_base
                                : e->backend.served_total(e->backend.ctx));
    s->armed_pc = -1;
    r->locked = true;
    r->lock_off = ev->offset;
    r->lock_len = ev->length;
    log_rec(e, s, ev, contended ? RES_CONTENTION : ok_or_late(e, s, executed),
            s->avail, executed);
    if (budget_account(e, sidx, false, now)) advance(e, sidx, now);
}

/* 1イベントを実行する。前提：READY かつ avail <= now */
static void dispatch(engine_t *e, int sidx, uint64_t now)
{
    seq_rt_t *s = &e->seqs[sidx];
    const ev_t *ev = cur_ev(s);
    if (ev == NULL) { s->state = SEQ_DONE; on_seq_exit(e, sidx); return; }

    switch (ev->action)
    {
    case EV_MARK:
        log_rec(e, s, ev, ok_or_late(e, s, now), s->avail, now);
        if (budget_account(e, sidx, false, now)) advance(e, sidx, now);
        break;

    case EV_IRQ_SET:
        e->backend.irq_set(e->backend.ctx, (int) (ev->aux & 0xFFu),
                           (int) ((ev->aux >> 8) & 1u));
        log_rec(e, s, ev, ok_or_late(e, s, now), s->avail, now);
        if (budget_account(e, sidx, false, now)) advance(e, sidx, now);
        break;

    case EV_END:
        log_rec(e, s, ev, RES_OK, s->avail, now);
        (void) budget_account(e, sidx, false, now);
        s->state = SEQ_DONE;
        on_seq_exit(e, sidx);
        break;

    case EV_WAIT_TIME:
        s->state = SEQ_WAIT_TIME;
        s->wake = now + ev->time;
        (void) budget_account(e, sidx, true, now);
        break;

    case EV_WAIT_SERVED:
        s->state = SEQ_WAIT_SERVED;
        if (e->present.active) {
            /* 提示開始直後の待ちは、提示開始時点の確定ベースライン(served_base)を基準にする。
             * EV_PRESENT～EV_WAIT_SERVED間に相手側が先行して読んだ語数kだけ
             * ライブのserved_total()が先行していると、目標値がk語過大になり
             * 提示終了後も到達できず永久待ちになるため。 */
            s->served_target = e->present.served_base + ev->cond_val;
        } else {
            s->served_target = e->backend.served_total(e->backend.ctx) + ev->cond_val;
        }
        (void) budget_account(e, sidx, true, now);
        break;

    case EV_WAIT_SYNC: {
        int bidx = find_barrier(e, ev->aux);
        if (bidx < 0) { fault_seq(e, sidx, RES_SYNC_ERROR, now); break; }
        barrier_rt_t *br = &e->barriers[bidx];
        if (br->broken) { fault_seq(e, sidx, br->break_result, now); break; }
        if (!br->has_arrival) { br->has_arrival = true; br->first_arrival = now; }
        br->arrived |= (1u << sidx);
        s->barrier_idx = bidx;
        /* 全員到着か */
        bool all = true;
        for (uint32_t p = 0; p < br->desc->n_participants; p++)
        {
            int psi = find_seq(e, br->desc->participants[p]);
            if (psi < 0 || !(br->arrived & (1u << psi))) { all = false; break; }
        }
        if (all)
        {
            br->arrived = 0;
            br->has_arrival = false;
            for (uint32_t i = 0; i < e->n_seqs; i++)
            {
                seq_rt_t *w = &e->seqs[i];
                bool is_waiter = ((int) i == sidx) ||
                    (w->state == SEQ_WAIT_SYNC && w->barrier_idx == bidx);
                if (is_waiter)
                {
                    const ev_t *wev = cur_ev(w);
                    log_rec(e, w, wev, RES_OK, w->avail, now);
                    w->state = SEQ_READY;
                    if (budget_account(e, (int) i, true, now))
                        advance(e, (int) i, now);
                }
            }
        }
        else
        {
            s->state = SEQ_WAIT_SYNC;
            (void) budget_account(e, sidx, true, now);
        }
        break;
    }

    case EV_BRANCH: {
        /* 位置参照はテーブル供給専用（No.14 の適用範囲） */
        if (s->desc->source != NULL) { fault_seq(e, sidx, RES_RANGE, now); break; }
        bool take = false;
        if (ev->cond == COND_ALWAYS) take = true;
        else if (ev->cond == COND_SERVED_GE)
            take = e->backend.served_total(e->backend.ctx) >= ev->cond_val;
        else if (ev->cond == COND_TIME_GE)
            take = now >= ev->cond_val;
        log_rec(e, s, ev, RES_OK, s->avail, now);
        if (budget_account(e, sidx, false, now))
        {
            s->pc = take ? ev->target : s->pc + 1;
            if (s->pc >= s->desc->n_events) { s->state = SEQ_DONE; on_seq_exit(e, sidx); }
            else compute_avail(s, now);
        }
        break;
    }

    case EV_LOOP: {
        /* 位置参照はテーブル供給専用（No.14 の適用範囲） */
        if (s->desc->source != NULL) { fault_seq(e, sidx, RES_RANGE, now); break; }
        bool jump = false;
        if (s->loop_pc != (int) s->pc) { s->loop_pc = (int) s->pc; s->loop_remain = (int64_t) ev->aux; }
        if (s->loop_remain > 0) { s->loop_remain--; jump = true; }
        else s->loop_pc = -1;
        log_rec(e, s, ev, RES_OK, s->avail, now);
        if (budget_account(e, sidx, false, now))
        {
            s->pc = jump ? ev->target : s->pc + 1;
            if (s->pc >= s->desc->n_events) { s->state = SEQ_DONE; on_seq_exit(e, sidx); }
            else compute_avail(s, now);
        }
        break;
    }

    case EV_PRESENT: {
        int ridx = find_region(e, ev->region);
        if (ridx < 0 || ev->offset + ev->length > e->regions[ridx].d.capacity_words)
        {
            fault_seq(e, sidx, RES_RANGE, now);
            break;
        }
        region_rt_t *r = &e->regions[ridx];
        if (ev->generation != r->d.generation)
        {
            fault_seq(e, sidx, RES_DATA_STALE, now);
            break;
        }
        if (ev->offset + ev->length > r->d.loaded_words)
        {
            if (!s->underrun_logged)
            {
                log_rec(e, s, ev, RES_DATA_UNDERRUN, s->avail, now);
                s->underrun_logged = true;
            }
            s->state = SEQ_WAIT_DATA;
            (void) budget_account(e, sidx, true, now);
            break;
        }
        s->underrun_logged = false;
        if (e->present.active)
        {
            s->state = SEQ_WAIT_PRESENT;   /* 調停待ち。記録は提示時に行う */
            s->present_contended = true;
            (void) budget_account(e, sidx, true, now);
            break;
        }
        do_present(e, sidx, ev, now, s->present_contended);
        s->present_contended = false;
        break;
    }

    default:
        fault_seq(e, sidx, RES_RANGE, now);
        break;
    }
}

/* ---------------- 生成・検証 ---------------- */

static engine_t *engine_init_common(engine_t *e, const backend_t *backend,
                                    const seq_desc_t *seqs, uint32_t n_seqs,
                                    const barrier_desc_t *barriers, uint32_t n_barriers,
                                    const region_desc_t *regions, uint32_t n_regions)
{
    e->backend = *backend;
    e->n_seqs = n_seqs;
    e->n_barriers = n_barriers;
    e->n_regions = n_regions;
    for (uint32_t i = 0; i < n_seqs; i++)
    {
        e->seqs[i].desc = &seqs[i];
        e->seqs[i].loop_pc = -1;
    }
    for (uint32_t i = 0; i < n_barriers; i++)
        e->barriers[i].desc = &barriers[i];
    for (uint32_t i = 0; i < n_regions; i++)
        e->regions[i].d = regions[i];
    return e;
}

engine_t *engine_create(const backend_t *backend,
                        const seq_desc_t *seqs, uint32_t n_seqs,
                        const barrier_desc_t *barriers, uint32_t n_barriers,
                        const region_desc_t *regions, uint32_t n_regions)
{
    if (n_seqs > ENGINE_MAX_SEQ || n_barriers > ENGINE_MAX_BARRIER ||
        n_regions > ENGINE_MAX_REGION)
        return NULL;
    engine_t *e = (engine_t *) calloc(1, sizeof(engine_t));
    if (e == NULL) return NULL;
    return engine_init_common(e, backend, seqs, n_seqs, barriers, n_barriers,
                              regions, n_regions);
}

size_t engine_storage_size(void) { return sizeof(engine_t); }

#if defined(__arm__)
/* ターゲット（ARM EABI）では、固定サイズ ENGINE_STORAGE_SIZE と
 * 実体 sizeof(engine_t) の一致をビルド時に保証する。ホスト ABI
 * ではポインタ幅の差で sizeof が変わるため検証対象外（ホストは
 * engine_storage_size() で動的に得る）。 */
_Static_assert(ENGINE_STORAGE_SIZE == sizeof(engine_t),
               "ENGINE_STORAGE_SIZE must equal sizeof(engine_t) on target");
_Static_assert((ENGINE_STORAGE_SIZE % 8U) == 0U,
               "engine storage size must be a multiple of 8");
#endif

engine_t *engine_create_static(void *storage, size_t storage_size,
                               const backend_t *backend,
                               const seq_desc_t *seqs, uint32_t n_seqs,
                               const barrier_desc_t *barriers, uint32_t n_barriers,
                               const region_desc_t *regions, uint32_t n_regions)
{
    if (storage == NULL || storage_size < sizeof(engine_t))
        return NULL;
    if (n_seqs > ENGINE_MAX_SEQ || n_barriers > ENGINE_MAX_BARRIER ||
        n_regions > ENGINE_MAX_REGION)
        return NULL;
    memset(storage, 0, sizeof(engine_t));
    return engine_init_common((engine_t *) storage, backend, seqs, n_seqs,
                              barriers, n_barriers, regions, n_regions);
}

static void err_add(engine_t *e, const char *msg)
{
    size_t cur = strlen(e->errors);
    snprintf(e->errors + cur, sizeof(e->errors) - cur, "%s; ", msg);
}

uint32_t engine_validate(engine_t *e)
{
    uint32_t errs = 0;
    e->errors[0] = '\0';
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        const seq_desc_t *d = e->seqs[i].desc;
        /* 供給元方式の列は、供給元が自身の保持データを検証する */
        if (d->source != NULL) continue;
        for (uint32_t j = 0; j < d->n_events; j++)
        {
            const ev_t *ev = &d->events[j];
            if (ev->action == EV_PRESENT)
            {
                int ridx = find_region(e, ev->region);
                if (ridx < 0) { errs++; err_add(e, "PRESENT: unknown region"); }
                else if (ev->offset + ev->length > e->regions[ridx].d.capacity_words)
                { errs++; err_add(e, "PRESENT: range exceeds region"); }
            }
            if ((ev->action == EV_BRANCH || ev->action == EV_LOOP) &&
                ev->target >= d->n_events)
            { errs++; err_add(e, "BRANCH/LOOP: target out of range"); }
            if (ev->action == EV_WAIT_SYNC && find_barrier(e, ev->aux) < 0)
            { errs++; err_add(e, "WAIT_SYNC: unknown barrier"); }
        }
    }
    for (uint32_t b = 0; b < e->n_barriers; b++)
    {
        const barrier_desc_t *bd = e->barriers[b].desc;
        if (bd->timeout == 0 && !bd->allow_infinite)
        { errs++; err_add(e, "barrier: timeout required"); }
        for (uint32_t p = 0; p < bd->n_participants; p++)
            if (find_seq(e, bd->participants[p]) < 0)
            { errs++; err_add(e, "barrier: participant not found"); }
    }
    return errs;
}

const char *engine_last_errors(engine_t *e) { return e->errors; }

bool engine_start_check(engine_t *e)
{
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        const seq_desc_t *d = e->seqs[i].desc;
        /* 供給元方式の列は、世代の整合を各 PRESENT の実行時に見る */
        if (d->source != NULL) continue;
        for (uint32_t j = 0; j < d->n_events; j++)
        {
            const ev_t *ev = &d->events[j];
            if (ev->action == EV_PRESENT)
            {
                int ridx = find_region(e, ev->region);
                if (ridx < 0 || ev->generation != e->regions[ridx].d.generation)
                    return false;
            }
        }
    }
    return true;
}

void engine_start(engine_t *e, uint64_t start_time)
{
    /* 再実行（RESET 相当）のため、実行時状態を全て初期化する。
     * 領域の内容（loaded_words／世代）は転送層が管理する
     * 状態であり、開始では触らない（§3.4、開始前チェックで
     * 世代の整合を見る）。 */
    for (uint32_t b = 0; b < e->n_barriers; b++)
    {
        e->barriers[b].arrived = 0;
        e->barriers[b].broken = false;
        e->barriers[b].break_result = 0;
        e->barriers[b].has_arrival = false;
        e->barriers[b].first_arrival = 0;
    }
    e->log_count = 0;
    e->resp_head = e->resp_tail = e->resp_count = 0;
    e->log_overflow = false;
    memset(&e->log_agg, 0, sizeof(e->log_agg));
    e->src_error = false;
    e->total_executed = 0;
    e->present.active = false;
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        seq_rt_t *s = &e->seqs[i];
        s->pc = 0;
        s->state = SEQ_READY;
        s->executed = 0;
        s->no_progress = 0;
        s->last_time = start_time;
        s->last_served = e->backend.served_total(e->backend.ctx);
        s->loop_pc = -1;
        s->loop_remain = 0;
        s->armed_pc = -1;
        s->underrun_logged = false;
        s->present_contended = false;
        s->barrier_idx = -1;
        s->served_target = 0;
        s->wake = 0;
        s->cur_state = 0;
        s->wait_src = false;
        if (s->desc->source != NULL)
        {
            s->desc->source->reset(s->desc->source->ctx);
            int r = src_fetch(e, s);
            if (r == 0)       s->state = SEQ_DONE;
            else if (r == -1) s->state = SEQ_WAIT_DATA;
            else if (r == -2) s->state = SEQ_FAULT;
        }
        s->anchor = start_time;
        compute_avail(s, start_time);
    }
    e->prev_served = e->backend.served_total(e->backend.ctx);
    e->started = true;
}

void engine_stop(engine_t *e)
{
    uint64_t now = e->backend.now64(e->backend.ctx);
    for (uint32_t b = 0; b < e->n_barriers; b++)
        break_barrier(e, (int) b, RES_SYNC_ERROR);
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        seq_rt_t *s = &e->seqs[i];
        if (s->state != SEQ_DONE && s->state != SEQ_FAULT)
        {
            const ev_t *ev = cur_ev(s);
            if (ev != NULL) log_rec(e, s, ev, RES_SYNC_ERROR, s->avail, now);
            s->state = SEQ_FAULT;
        }
    }
    if (e->present.active)
    {
        e->backend.present_clear(e->backend.ctx);
        e->present.active = false;
    }
    e->resp_head = e->resp_tail = e->resp_count = 0;
    e->started = false;
}

/* ---------------- 領域API（§3.4） ---------------- */

bool engine_region_write(engine_t *e, uint16_t region, uint32_t offset, uint32_t length)
{
    int ridx = find_region(e, region);
    if (ridx < 0) return false;
    region_rt_t *r = &e->regions[ridx];
    if (offset + length > r->d.capacity_words) return false;
    if (r->locked &&
        offset < r->lock_off + r->lock_len && r->lock_off < offset + length)
        return false;   /* 参照中（提示中）範囲への上書き禁止 */
    return true;
}

bool engine_region_extend_load(engine_t *e, uint16_t region, uint32_t loaded_words)
{
    int ridx = find_region(e, region);
    if (ridx < 0) return false;
    region_rt_t *r = &e->regions[ridx];
    if (loaded_words < r->d.loaded_words || loaded_words > r->d.capacity_words)
        return false;
    if (r->locked)
    {
        uint32_t from = r->d.loaded_words;
        if (from < r->lock_off + r->lock_len && r->lock_off < loaded_words)
            return false;   /* ロック範囲への書き込みになる */
    }
    r->d.loaded_words = loaded_words;
    /* WAIT_DATA の再評価は step で行う */
    for (uint32_t i = 0; i < e->n_seqs; i++)
        if (e->seqs[i].state == SEQ_WAIT_DATA) e->seqs[i].state = SEQ_READY;
    return true;
}

bool engine_region_bump_generation(engine_t *e, uint16_t region)
{
    int ridx = find_region(e, region);
    if (ridx < 0) return false;
    e->regions[ridx].d.generation++;
    return true;
}

/* ---------------- ステップ ---------------- */

void engine_step(engine_t *e)
{
    if (!e->started) return;
    uint64_t now = e->backend.now64(e->backend.ctx);
    uint64_t served = e->backend.served_total(e->backend.ctx);
    bool progressed = false;

    /* 提示の完了判定 */
    if (e->present.active &&
        served - e->present.served_base >= e->present.length)
    {
        int ridx = find_region(e, e->present.region);
        if (ridx >= 0) e->regions[ridx].locked = false;
        e->backend.present_clear(e->backend.ctx);
        e->present.active = false;
        progressed = true;
        /* 調停：待っている PRESENT を1つ解放する（§3.2） */
        int best = -1;
        for (uint32_t i = 0; i < e->n_seqs; i++)
        {
            if (e->seqs[i].state != SEQ_WAIT_PRESENT) continue;
            if (best < 0) { best = (int) i; continue; }
            const seq_rt_t *a = &e->seqs[i], *b = &e->seqs[best];
            if (a->desc->arb_prio > b->desc->arb_prio ||
                (a->desc->arb_prio == b->desc->arb_prio &&
                 (a->avail < b->avail ||
                  (a->avail == b->avail && a->desc->seq_id < b->desc->seq_id))))
                best = (int) i;
        }
        if (best >= 0) e->seqs[best].state = SEQ_READY;
    }

    /* 動的提示（応答）：期限が来ていてバスが空いていれば開始する。
     * 塞がっていた場合は waited を立て、競合として記録する */
    if (e->resp_count > 0)
    {
        resp_entry_t * rq = &e->resp_q[e->resp_head];
        if (now >= rq->at)
        {
            if (e->present.active)
            {
                rq->waited = true;
            }
            else
            {
                int ridx = find_region(e, rq->region);
                if (ridx >= 0)
                {
                    e->backend.present(e->backend.ctx, rq->region,
                                       rq->offset, rq->length);
                    e->present.active = true;
                    e->present.from_resp = true;
                    e->present.seq_idx = -1;
                    e->present.resp_ev_id = rq->ev_id;
                    e->present.region = rq->region;
                    e->present.offset = rq->offset;
                    e->present.length = rq->length;
                    e->present.served_base =
                        (e->backend.present_base != NULL)
                            ? e->backend.present_base(e->backend.ctx)
                            : e->backend.served_total(e->backend.ctx);
                    e->regions[ridx].locked = true;
                    e->regions[ridx].lock_off = rq->offset;
                    e->regions[ridx].lock_len = rq->length;
                    {
                        exec_log_t r;
                        r.ev_id = rq->ev_id;
                        r.seq_id = 0xFFu;
                        r.action = EV_PRESENT;
                        r.result = rq->waited ? RES_CONTENTION
                            : ((now - rq->at) > e->late_tol ? RES_LATE
                                                            : RES_OK);
                        r.scheduled = rq->at;
                        r.executed = now;
                        r.delay = (int64_t) now - (int64_t) rq->at;
                        r.src_ref = 0;
                        r.prov = 0;
                        r.flags = 0;
                        log_store(e, &r, 0);
                    }
                    progressed = true;
                }
                e->resp_head = (e->resp_head + 1) % ENGINE_RESP_QUEUE;
                e->resp_count--;
            }
        }
    }

    /* 供給待ちの再試行（供給元方式の列だけ） */
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        seq_rt_t *s = &e->seqs[i];
        if (s->state != SEQ_WAIT_DATA || !s->wait_src) continue;
        int r = src_fetch(e, s);
        if (r == 1)
        {
            s->state = SEQ_READY;
            compute_avail(s, now);
            progressed = true;
        }
        else if (r == 0)
        {
            s->state = SEQ_DONE;
            on_seq_exit(e, (int) i);
            progressed = true;
        }
        else if (r == -2)
        {
            fault_seq(e, (int) i, RES_RANGE, now);
            progressed = true;
        }
    }

    /* 待機の完了 */
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        seq_rt_t *s = &e->seqs[i];
        if (s->state == SEQ_WAIT_TIME && now >= s->wake)
        {
            const ev_t *ev = cur_ev(s);
            log_rec(e, s, ev, RES_OK, s->avail, s->wake);
            advance(e, (int) i, s->wake);
            progressed = true;
        }
        else if (s->state == SEQ_WAIT_SERVED && served >= s->served_target)
        {
            const ev_t *ev = cur_ev(s);
            log_rec(e, s, ev, RES_OK, s->avail, now);
            advance(e, (int) i, now);
            progressed = true;
        }
    }

    /* バリアのタイムアウト（§4.4） */
    for (uint32_t b = 0; b < e->n_barriers; b++)
    {
        barrier_rt_t *br = &e->barriers[b];
        if (!br->broken && br->has_arrival && br->desc->timeout > 0 &&
            now > br->first_arrival + br->desc->timeout)
            break_barrier(e, (int) b, RES_SYNC_TIMEOUT);
    }

    /* ディスパッチ */
    uint32_t budget = ENGINE_DEFAULT_STEP_BUDGET;
    while (budget-- > 0)
    {
        int best = -1;
        for (uint32_t i = 0; i < e->n_seqs; i++)
        {
            seq_rt_t *s = &e->seqs[i];
            if (s->state != SEQ_READY || s->avail > now) continue;
            if (best < 0) { best = (int) i; continue; }
            const seq_rt_t *a = s, *bb = &e->seqs[best];
            const ev_t *aev = cur_ev(a), *bev = cur_ev(bb);
            bool a_pres = aev && aev->action == EV_PRESENT;
            bool b_pres = bev && bev->action == EV_PRESENT;
            if (a->avail < bb->avail) best = (int) i;
            else if (a->avail == bb->avail)
            {
                if (a_pres && b_pres &&
                    a->desc->arb_prio > bb->desc->arb_prio) best = (int) i;
                else if (a_pres == b_pres &&
                         a->desc->seq_id < bb->desc->seq_id) best = (int) i;
                else if (a_pres && !b_pres && a->avail < bb->avail) best = (int) i;
            }
        }
        if (best < 0) break;
        dispatch(e, best, now);
        progressed = true;
        now = e->backend.now64(e->backend.ctx);
    }

    /* 循環待ち検出（§4.4）：誰も進めず、時刻待ちも無く、
     * 提示の消化も進んでいないのにバリア到着が残っている */
    if (!progressed && e->started)
    {
        bool any_blocked = false, any_time_wait = false, all_blocked = true;
        for (uint32_t i = 0; i < e->n_seqs; i++)
        {
            int st = e->seqs[i].state;
            if (st == SEQ_DONE || st == SEQ_FAULT) continue;
            any_blocked = true;
            if (st == SEQ_READY) all_blocked = false;
            if (st == SEQ_WAIT_TIME) any_time_wait = true;
        }
        bool served_stalled = (served == e->prev_served);
        if (any_blocked && all_blocked && !any_time_wait &&
            (!e->present.active || served_stalled))
        {
            for (uint32_t b = 0; b < e->n_barriers; b++)
                if (!e->barriers[b].broken && e->barriers[b].has_arrival)
                    break_barrier(e, (int) b, RES_SYNC_DEADLOCK);
        }
    }
    /* アーミング：次の PRESENT が先行幅以内に入ったら事前提示する。
     * バックエンドが「まだ用意できない」と返した場合は次の step で
     * 再試行する。信号の実変化は予定時刻の present（確定）から。 */
    if (e->backend.present_arm != NULL && e->arm_lead > 0)
    {
        for (uint32_t i = 0; i < e->n_seqs; i++)
        {
            seq_rt_t *s = &e->seqs[i];
            if (s->state != SEQ_READY || s->armed_pc == (int32_t) s->pc) continue;
            const ev_t *ev = cur_ev(s);
            if (ev == NULL || ev->action != EV_PRESENT) continue;
            if (s->avail < now || s->avail - now > e->arm_lead) continue;
            if (e->backend.present_arm(e->backend.ctx, ev->region, ev->offset,
                                       ev->length, s->avail) == 0)
            {
                s->armed_pc = (int32_t) s->pc;
                s->armed_served_base = e->backend.served_total(e->backend.ctx);
            }
        }
    }
    e->prev_served = e->backend.served_total(e->backend.ctx);
}

void engine_set_timing(engine_t *e, uint64_t late_tol, uint64_t arm_lead)
{
    e->late_tol = late_tol;
    e->arm_lead = arm_lead;
}

bool engine_all_done(engine_t *e)
{
    if (e->present.active) return false;   /* 提示の消化が終わるまでランは終わらない */
    if (e->resp_count > 0) return false;   /* 応答提示の消化も終わるまで */
    for (uint32_t i = 0; i < e->n_seqs; i++)
    {
        int st = e->seqs[i].state;
        if (st != SEQ_DONE && st != SEQ_FAULT) return false;
    }
    return true;
}

int engine_seq_state(engine_t *e, uint8_t seq_id)
{
    int i = find_seq(e, seq_id);
    return i < 0 ? -1 : e->seqs[i].state;
}

uint32_t engine_log_count(engine_t *e) { return e->log_count; }

const exec_log_t *engine_log(engine_t *e, uint32_t idx)
{
    return idx < e->log_count ? &e->logbuf[idx] : NULL;
}

uint64_t engine_total_executed(engine_t *e) { return e->total_executed; }

bool engine_supply_error(engine_t *e) { return e->src_error; }

void engine_set_log_tier3(engine_t *e, uint32_t abnormal_cap)
{
    e->log_tier3 = true;
    e->log_abnormal_cap = abnormal_cap;
}

void engine_log_summary(engine_t *e, engine_log_summary_t *out)
{
    *out = e->log_agg;
    out->detail_overflow = e->log_agg.detail_overflow || e->log_overflow;
}

/* ---------------- 診断アクセサ（GUI 非依存の計測） ---------------- */

bool engine_region_status(engine_t *e, uint16_t region,
                          engine_region_status_t *out)
{
    int ridx = find_region(e, region);
    if (ridx < 0 || out == NULL) return false;
    region_rt_t *r = &e->regions[ridx];
    out->capacity_words = r->d.capacity_words;
    out->loaded_words = r->d.loaded_words;
    out->generation = r->d.generation;
    out->locked = r->locked;
    return true;
}

void engine_stats(engine_t *e, engine_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->executed = e->total_executed;
    out->log_count = e->log_count;
    out->log_overflow = e->log_overflow;
    int64_t maxd = 0;
    bool any = false;
    for (uint32_t i = 0; i < e->log_count; i++)
    {
        const exec_log_t *r = &e->logbuf[i];
        switch (r->result)
        {
        case RES_OK:            out->n_ok++; break;
        case RES_LATE:          out->n_late++; break;
        case RES_CONTENTION:    out->n_contention++; break;
        case RES_SYNC_TIMEOUT:  out->n_timeouts++; break;
        case RES_SYNC_ERROR:    out->n_errors++; break;
        case RES_SYNC_DEADLOCK: out->n_errors++; break;
        case RES_BUDGET:        out->n_errors++; break;
        case RES_DATA_STALE:    out->n_errors++; break;
        case RES_DATA_UNDERRUN: out->n_underrun++; break;
        case RES_RANGE:         out->n_errors++; break;
        default:                out->n_errors++; break;
        }
        if (!any || r->delay > maxd) { maxd = r->delay; any = true; }
    }
    out->max_delay = any ? maxd : 0;
    for (uint32_t i = 0; i < e->n_seqs; i++)
        if (e->seqs[i].state == SEQ_DONE) out->seqs_done++;
}

/* ---------------- 動的提示（要求・応答） ---------------- */

int engine_queue_present(engine_t *e, uint16_t region, uint32_t offset,
                         uint32_t length, uint64_t at, uint32_t ev_id)
{
    if (find_region(e, region) < 0) return -2;
    if (e->resp_count >= ENGINE_RESP_QUEUE) return -1;
    resp_entry_t * rq = &e->resp_q[e->resp_tail];
    rq->region = region;
    rq->offset = offset;
    rq->length = length;
    rq->at = at;
    rq->ev_id = ev_id;
    rq->waited = false;
    e->resp_tail = (e->resp_tail + 1) % ENGINE_RESP_QUEUE;
    e->resp_count++;
    return 0;
}

uint32_t engine_resp_pending(const engine_t *e)
{
    return e->resp_count;
}
