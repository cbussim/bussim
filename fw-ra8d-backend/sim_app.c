/*
 * sim_app.c -- FreeRTOS 統合層の実装
 *
 * タスク構成（静的確保。ヒープは初期化後使わない）：
 *   engine_task （優先度：アプリ内最高）… engine_step と滞留監視。
 *     割込みからの通知は受けない（方式(a)、2026-11-14 決定）。
 *     RD 割込みは提示完了カウンタを加算するだけで、本タスクが
 *     ulTaskNotifyTake の 1 tick タイムアウトで周期的に起き、
 *     カウンタの差分と受信 FIFO を確認する（カウンタ・ポーリング）。
 *     1 tick で起きることを前提に、アーミング先行幅（P-67）が
 *     起床間隔より大きいことから予定を管理する。
 *     信号の実変化は GPT／割込み／バックエンドが担うため、
 *     この起床遅延は信号エッジに乗らない。
 *   record_task … 実行記録リングを読み、sim_record_sink へ渡す。
 *
 * 状態：2026-12-04 に実機（RA8D）で起動と UDP 受付を確認。
 * その際、読み手が無いと提示が完了せず実行記録が返らない
 * 欠陥が見つかり、滞留監視によるラン停止を追加した。
 */
#include "sim_app.h"
#include "backend_ra8d.h"
#include "../fw-txn/bus_txn.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include <string.h>

/* 構造体サイズのホスト／実機一致確認（2026-11-13 決定事項）。
 * SRAM 配分はホスト実測の ev_t=56／exec_log_t=40 を前提に
 * 組んである。実機側のサイズが異なればビルドがここで止まる。 */
_Static_assert(sizeof(ev_t) == 56, "ev_t size differs from host measurement");
_Static_assert(sizeof(exec_log_t) == 40, "exec_log_t size differs from host measurement");

#define ENGINE_TASK_PRIO   (configMAX_PRIORITIES - 2)
#define RECORD_TASK_PRIO   (configMAX_PRIORITIES - 4)
#define ENGINE_STACK_WORDS 1024
#define RECORD_STACK_WORDS 1024

/* 提示滞留の限界（engine_task の滞留監視）：
 * 提示が SERVING／STALLED のまま、読み進み（words_served）が
 * この時間まったく無い状態は、読み手が存在しない／停止して
 * いる状態であり、その提示は永久に完了しない。エンジンは
 * 提示の消化が終わるまでランを終えられないため、放置すると
 * 実行記録が PC に返らない。限界を超えたらランを停止し
 * （sim_app_stop）、記録を返送できる状態にする。
 * 換算は glue と同じ 120 counts/µs（PCLKD 120 MHz 前提）で
 * 1 秒。実機の読み手は提示を µs〜ms で読み切るため、正常な
 * 読みの途中経過がこの限界に当たることはない */
#define SIM_APP_STALL_LIMIT_COUNTS (120ULL * 1000000ULL)

/* DTCM 配置（r10）：本ファイルの s_txn と各タスクスタックは
 * FSP の .dtcm_bss セクションに置く。DTCM は CPU 専用で DMA
 * からアクセスできないため、置けるのは CPU だけが触るものに
 * 限る（タスクスタック、CPU が読み書きする処理状態）。
 * 起動時は BSP の bsp_init_dtcm() がゼロ初期化する。 */
static bus_txn_t s_txn __attribute__((section(".dtcm_bss")));

static engine_t *s_engine;
/* エンジン差替え（load_table）と記録読出し（record_task）の
 * 競合防止。エンジン実体は同一ストレージに作り直されるため、
 * 差替え中に record_task が読むと壊れた状態を見る。
 * engine_task の step は実行中のみで、その間 load は拒否
 * されるため対象外。stop は本ロックで step と直列化する */
static StaticSemaphore_t s_engine_lock_buf;
static SemaphoreHandle_t s_engine_lock;
static TaskHandle_t s_engine_task;
static StaticTask_t s_engine_tcb, s_record_tcb;
static StackType_t s_engine_stack[ENGINE_STACK_WORDS]
    __attribute__((section(".dtcm_bss"), aligned(8)));
static StackType_t s_record_stack[RECORD_STACK_WORDS]
    __attribute__((section(".dtcm_bss"), aligned(8)));
static uint32_t s_record_cursor;
static volatile bool s_running;

/* STOP ゲート（監査 P-2 の修正）：
 *   s_stop_gate … STOP 受付で立つ。以後の engine_step 開始を
 *     禁止する。sim_app_start で下ろす。
 *   s_step_busy … engine_task が処理ブロック（受信処理＋
 *     engine_step）の実行中であること。書き手は engine_task
 *     のみ、読み手は sim_app_stop のみ（単一書手・単一読手）。
 * ゲート判定と busy の立て／解除／観測はすべて
 * s_engine_lock の下で行う。完了待ち自体はロックを
 * 保持せずに行う（sim_app_stop を参照） */
static volatile bool s_stop_gate;
static volatile bool s_step_busy;

/* 接続仕様（段階5）：統合層が所有する記述子とストレージ。
 * エンジンは記述子を参照するため、実体はここに置く */
static void *s_storage;
static size_t s_storage_size;
static backend_t s_be;
static seq_desc_t s_descs[ENGINE_MAX_SEQ];
static barrier_desc_t s_barriers[ENGINE_MAX_BARRIER];
static region_desc_t s_regions[ENGINE_MAX_REGION];
static uint32_t s_n_descs, s_n_barriers, s_n_regions;
static uint64_t s_accepted_at;
static int64_t s_start_delay = -1;
static uint32_t s_log_tier3_cap = SIM_APP_LOG_TIER3_OFF;

void sim_app_set_log_tier3(uint32_t abnormal_cap)
{
    s_log_tier3_cap = abnormal_cap;
}

static int create_engine(void)
{
    s_engine = engine_create_static(s_storage, s_storage_size,
                                    &s_be, s_descs, s_n_descs,
                                    s_barriers, s_n_barriers,
                                    s_regions, s_n_regions);
    if (s_engine == NULL) return -1;
    if (engine_validate(s_engine) != 0) return -2;
    if (s_log_tier3_cap != SIM_APP_LOG_TIER3_OFF)
        engine_set_log_tier3(s_engine, s_log_tier3_cap);
    /* 時刻設定：期限超過の許容は 200 µs（エンジン時計で 24,000 カウント。
     * ホスト側ハーネスの 200 µs と同値）、アーミング先行 2 ms
     * （GPT 120 MHz 前提のカウント換算はプロジェクト側で調整） */
    engine_set_timing(s_engine, 24000, 240000);
    s_record_cursor = 0;
    return 0;
}

__attribute__((weak)) void sim_record_sink(const exec_log_t *rec)
{
    (void) rec;
}

static void engine_task(void *pv)
{
    (void) pv;
    /* 提示完了の検出（方式(a)、2026-11-14 決定）：RD 割込みは
     * 完了カウンタを加算するだけであり、本タスクが最大
     * 1 ティック周期で差分を確認する。エンジンの再評価は
     * 従来どおり本ループで行うため、完了後の処理が最大
     * 1 ティック遅れるだけで、バス上の応答や周期イベントの
     * 発生時刻は遅れない。 */
    uint32_t seen_complete = 0;
    /* 滞留監視の追跡状態（本タスクだけが触る） */
    uint64_t stall_since = 0;
    uint32_t stall_words = 0;
    bool     stall_tracking = false;
    for (;;)
    {
        (void) ulTaskNotifyTake(pdTRUE, 1);
        /* ゲート判定と busy の立てはロックの下で原子的に行う。
         * これにより、STOP 受付（ゲート立て）と step 開始が
         * すれ違うことはない。ロックの保持は判定の間だけで、
         * step 自体はロックなしで実行する */
        bool do_step = false;
        if (s_engine != NULL)
        {
            (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
            if (s_running && !s_stop_gate)
            {
                s_step_busy = true;
                do_step = true;
            }
            (void) xSemaphoreGive(s_engine_lock);
        }
        if (do_step)
        {
            uint32_t now_complete = backend_ra8d_completion_count();
            bool completed = (now_complete != seen_complete);
            seen_complete = now_complete;
            (void) completed; /* 検出位置の明示。処理は engine_step が担う */
            backend_ra8d_poll();
            /* 受信処理：FIFO → 組立・解釈・応答選択（タスク文脈） */
            if (s_txn.engine == s_engine)
                (void) bus_txn_poll(&s_txn,
                                    s_be.now64(s_be.ctx));
            engine_step(s_engine);
            /* 自然完了の s_running 更新は、busy 解除と同じ
             * ロック取得の中で行う（タスク文脈からの
             * s_running 書込みを mutex の下に統一するため。
             * P-2 同期確認）。この書込みは step の内側で
             * busy 解除より前に順序づけられるため、STOP 側が
             * busy 解除を観測した時点で本書込みも確定している */
            (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
            if (engine_all_done(s_engine)) s_running = false;  /* 自然完了 */
            s_step_busy = false;
            (void) xSemaphoreGive(s_engine_lock);
        }
        /* 滞留監視：提示が読み進まないまま限界を超えたら、
         * ランを停止して実行記録を返せる状態にする。
         * 本タスクから sim_app_stop を呼ぶのは安全である
         * （step は終わっており busy は下りている。ゲートが
         * 以後の step 開始を止める） */
        if (s_running && !s_stop_gate && s_be.now64 != NULL)
        {
            backend_ra8d_status_t bst;
            backend_ra8d_status(&bst);
            if (bst.flag_state == 1 || bst.flag_state == 2 || bst.flag_state == 3)
            {
                uint64_t now = s_be.now64(s_be.ctx);
                if (!stall_tracking || bst.words_served != stall_words)
                {
                    stall_tracking = true;
                    stall_words = bst.words_served;
                    stall_since = now;
                }
                else if (now - stall_since >= SIM_APP_STALL_LIMIT_COUNTS)
                {
                    stall_tracking = false;
                    sim_app_stop();
                }
            }
            else
            {
                stall_tracking = false;
            }
        }
        else
        {
            stall_tracking = false;
        }
    }
}

static void record_task(void *pv)
{
    (void) pv;
    for (;;)
    {
        if (s_engine != NULL)
        {
            (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
            uint32_t n = engine_log_count(s_engine);
            while (s_record_cursor < n)
            {
                const exec_log_t *rec = engine_log(s_engine, s_record_cursor);
                if (rec != NULL) sim_record_sink(rec);
                s_record_cursor++;
            }
            (void) xSemaphoreGive(s_engine_lock);
        }
        vTaskDelay(10);
    }
}

/* WR 割込みからの書込み取り込み（バックエンドへ登録する受け口）。
 * 割込み文脈で呼ばれるため、ピンの取り込みと FIFO への投入までで
 * 止める（sim_app_write_word の契約どおり） */
static void sim_app_wr_sink(void)
{
    sim_app_write_word(0, 0);
}

int sim_app_init(void *engine_storage, size_t engine_storage_size,
                 const seq_desc_t *seqs, uint32_t n_seqs,
                 const barrier_desc_t *barriers, uint32_t n_barriers,
                 const region_desc_t *regions, uint32_t n_regions)
{
    if (n_seqs > ENGINE_MAX_SEQ || n_barriers > ENGINE_MAX_BARRIER ||
        n_regions > ENGINE_MAX_REGION)
        return -5;
    backend_ra8d_cfg_t cfg;
    backend_ra8d_cfg_defaults(&cfg);
    backend_ra8d_init(&cfg, &s_be);
    bus_txn_init(&s_txn);
    /* バックエンド初期化の失敗伝播（監査 P-3）：失敗時は
     * エンジン生成もタスク生成も行わず、通常動作へ進まない。
     * 失敗の内訳は backend_ra8d_init_error() で識別できる */
    if (backend_ra8d_init_status() != 0) return -7;
    backend_ra8d_set_write_sink(sim_app_wr_sink);
    s_stop_gate = false;
    s_step_busy = false;

    s_storage = engine_storage;
    s_storage_size = engine_storage_size;
    if (seqs != NULL && n_seqs > 0)
        memcpy(s_descs, seqs, sizeof(seq_desc_t) * n_seqs);
    if (barriers != NULL && n_barriers > 0)
        memcpy(s_barriers, barriers, sizeof(barrier_desc_t) * n_barriers);
    if (regions != NULL && n_regions > 0)
        memcpy(s_regions, regions, sizeof(region_desc_t) * n_regions);
    s_n_descs = n_seqs;
    s_n_barriers = n_barriers;
    s_n_regions = n_regions;

    s_engine_lock = xSemaphoreCreateMutexStatic(&s_engine_lock_buf);
    if (s_engine_lock == NULL) return -6;
    (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
    int rc = create_engine();
    (void) xSemaphoreGive(s_engine_lock);
    if (rc != 0) return rc;

    s_engine_task = xTaskCreateStatic(engine_task, "engine", ENGINE_STACK_WORDS,
                                      NULL, ENGINE_TASK_PRIO, s_engine_stack,
                                      &s_engine_tcb);
    if (s_engine_task == NULL) return -3;
    if (xTaskCreateStatic(record_task, "record", RECORD_STACK_WORDS,
                          NULL, RECORD_TASK_PRIO, s_record_stack,
                          &s_record_tcb) == NULL)
        return -4;
    return 0;
}

int sim_app_load_table(const seq_desc_t *descs, uint32_t n_descs,
                       const region_desc_t *regions, uint32_t n_regions)
{
    if (s_running) return -3;          /* 実行中は触れない */
    if (descs == NULL || n_descs == 0 || n_descs > ENGINE_MAX_SEQ)
        return -5;
    if (n_regions > ENGINE_MAX_REGION) return -5;
    memcpy(s_descs, descs, sizeof(seq_desc_t) * n_descs);
    s_n_descs = n_descs;
    if (regions != NULL && n_regions > 0)
        memcpy(s_regions, regions, sizeof(region_desc_t) * n_regions);
    if (n_regions > 0) s_n_regions = n_regions;
    s_start_delay = -1;
    (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
    int rc = create_engine();
    (void) xSemaphoreGive(s_engine_lock);
    if (rc == 0) {
        /* 応答領域が表にあればトランザクション層を接続する */
        for (uint32_t i = 0; i < s_n_regions; i++) {
            if (s_regions[i].id == BUS_TXN_RESP_REGION) {
                uint16_t * words = backend_ra8d_region_words(
                                       BUS_TXN_RESP_REGION);
                if (words != NULL)
                    bus_txn_attach_engine(&s_txn, s_engine, words,
                                          BUS_TXN_MAX_PKT_WORDS);
            }
        }
    }
    return rc;
}

int sim_app_is_running(void)
{
    return s_running ? 1 : 0;
}

engine_t *sim_app_engine(void)
{
    return s_engine;
}

bus_txn_t * sim_app_txn(void)
{
    return &s_txn;
}

void sim_app_write_word(uint16_t addr, uint16_t data)
{
    (void) addr; (void) data;
    uint16_t a, d;
    if (backend_ra8d_write_capture(&a, &d) == 0) return;  /* 競合は記録済み */
    /* 割込み文脈で安全なのは FIFO へ積むところまで。
     * 組立以降は engine_task の bus_txn_poll が担う */
    (void) bus_txn_push_word(&s_txn, a, d);
}

void sim_app_note_accept(uint64_t accepted_at)
{
    s_accepted_at = accepted_at;
}

int64_t sim_app_start_delay(void)
{
    return s_start_delay;
}

int sim_app_start(uint64_t start_time)
{
    if (s_engine == NULL) return -1;
    /* 状態更新（ゲート解除・記録カーソル・engine_start・
     * s_running）は s_engine_lock の下で行い、engine_task の
     * ゲート判定および STOP 側のゲート操作と同期を統一する
     * （P-2 同期確認）。START と STOP は呼出し経路上も単一の
     * 受信タスク文脈から直列に呼ばれるが（監査報告参照）、
     * 本ロックにより呼出し側の直列性だけに依存しない。
     * 本関数を本ロック保持中に呼ぶ経路はなく、engine_start
     * も本ロックを取らないため、再入・デッドロックは
     * 生じない（本 mutex は非再帰） */
    if (s_engine_lock != NULL)
        (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
    s_stop_gate = false;   /* 前回セッションの STOP ゲートを解除 */
    s_record_cursor = 0;
    if (s_accepted_at != 0 && s_be.now64 != NULL) {
        uint64_t now = s_be.now64(s_be.ctx);
        s_start_delay = (int64_t)(now - s_accepted_at);
    }
    /* engine_start の start_time はエンジンの時計（backend の now64）と
     * 同じドメインの値で渡す。引数 start_time はグルー側時計の値で、
     * ドメインの一致は保証されない（グルー試験の 2^32 境界ケースでは
     * 両時計が食い違う）。Abs 時刻のアンカーはエンジン時計で取る。 */
    uint64_t engine_now = (s_be.now64 != NULL) ? s_be.now64(s_be.ctx)
                                               : start_time;
    engine_start(s_engine, engine_now);
    s_running = true;
    if (s_engine_lock != NULL)
        (void) xSemaphoreGive(s_engine_lock);
    /* 初回 step をエンジンタスクの 1 ティック待ちに委ねると、開始から
     * 初回イベント実行までに最大 1 ティックの起動遅延が入り、そのまま
     * 初回イベントの遅延として記録される。開始直後に通知して即時に
     * step させる。 */
    if (s_engine_task != NULL)
        xTaskNotifyGive(s_engine_task);
    return 0;
}

void sim_app_engine_lock(void)
{
    if (s_engine_lock != NULL)
        (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
}

void sim_app_engine_unlock(void)
{
    if (s_engine_lock != NULL)
        (void) xSemaphoreGive(s_engine_lock);
}

void sim_app_stop(void)
{
    /* 受付時点：ゲートを立てる（ロックの下で engine_task の
     * ゲート判定と原子的に行う）。以後、新規の engine_step
     * は開始されない */
    (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
    s_stop_gate = true;
    (void) xSemaphoreGive(s_engine_lock);

    /* 完了待ち：実行中の step があれば、その完了を待つ。
     * busy の観測は s_engine_lock の下で行う。busy の立て／
     * 解除も同じロックの下で行われるため、タスク間の可視性
     * と同期は mutex が保証する（volatile のみに依存しない。
     * P-2 同期確認での統一）。観測の瞬間だけロックを取り、
     * 待ちの間は保持しない。engine_task は step を進められ、
     * record_task も記録を読める。step は予算つき
     * ディスパッチで構成される有限の処理であるため、
     * この待ちは有界である */
    for (;;)
    {
        (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
        bool busy = s_step_busy;
        (void) xSemaphoreGive(s_engine_lock);
        if (!busy) break;
        vTaskDelay(1);
    }

    /* 完了時点：step が止まっている状態で、ロックの下で
     * s_running を下ろし engine_stop する。以後、記録が
     * 追記されることはなく、件数と内容は確定する。
     * 本関数から戻った後に EXECLOG を生成してよい */
    (void) xSemaphoreTake(s_engine_lock, portMAX_DELAY);
    s_running = false;
    if (s_engine != NULL) engine_stop(s_engine);
    (void) xSemaphoreGive(s_engine_lock);
}
