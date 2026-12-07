/*
 * backend_ra8d.c -- AP-RA8D-0A 実バスバックエンド実装
 *
 * 信号の実変化は本ファイル（GPT・割込み・GPIO）が担い、エンジンの
 * engine_step は予定とデータの管理に徹する（アーミング方式、P-67）。
 * 信号の開始はアーミング時に開始タイマ（g_start_timer）へ予定時刻を
 * 登録し、その発火割込みから自律的に行う。エンジンタスクの起床遅延は
 * 開始時刻に影響しない。開始後の語送りは RD 割込みが担う。
 *
 * ピン割当（hardware-confirmation-2026-11-13.md §3 で照合済み）：
 *   D0-D6 = PORT6 bit1-7、D7 = PORTA bit0、D8-D14 = PORT6 bit9-15、
 *   D15 = PORTA bit8（提示中だけ出力。それ以外は入力＝ハイZ）
 *   A0 = P112、A1-A13 = PORT3 bit0-12、RD = PA01（入力、負論理）
 *   NOTIFY(FLAG/IRQ2) = P509、HC応答 = P510、セクタ = P206、HC要求 = P001
 *   WR = PA10（CN1.41、入力、IRQ4。基板マニュアルの端子割り当て表）
 *
 * 状態：ホストではスタブヘッダで構文確認のみ。FSP 実ビルドと
 * 実機動作は未実施（区別して報告すること）。
 */
#include "backend_ra8d.h"

#include "hal_data.h"   /* FSP生成：g_logic_timer 等の宣言 */
#include "iodefine.h"   /* R_PORTx レジスタ */

#include <string.h>

/* ---------------- ピン操作 ---------------- */
#define P6_DATA_MASK   0x0000FEFEu
#define PA_DATA_MASK   0x00000101u
#define PORT5_NOTIFY   (1u << 9)    /* P509 */
#define PORT5_HCRESP   (1u << 10)   /* P510 */
#define PORT2_SECTOR   (1u << 6)    /* P206 */
#define PORT10_WR      (1u << 10)   /* PA10：相手の書込みストローブ */

/* 相手が書込み中か（WR はアクティブロー。立下りで取り込む手順
 * のため、Low の間が書込みの宣言に相当する） */
static bool wr_active(void)
{
    return (R_PORT10->PIDR & PORT10_WR) == 0u;
}

static inline void drive_word(uint16_t w)
{
    uint32_t p6 = ((uint32_t) (w & 0x007Fu) << 1) | ((uint32_t) (w & 0x7F00u) << 1);
    uint32_t pa = ((uint32_t) (w & 0x0080u) >> 7) | ((uint32_t) (w & 0x8000u) >> 7);
    R_PORT6->PODR = (uint16_t) ((R_PORT6->PODR & (uint16_t) ~P6_DATA_MASK) | (p6 & P6_DATA_MASK));
    R_PORT10->PODR = (uint16_t) ((R_PORT10->PODR & (uint16_t) ~PA_DATA_MASK) | (pa & PA_DATA_MASK));
}

static bool s_driving;   /* DATA を駆動中（提示中） */

static inline void data_pins_output(void)
{
    R_PORT6->PDR |= P6_DATA_MASK;
    R_PORT10->PDR |= PA_DATA_MASK;
    s_driving = true;
}

static inline void data_pins_input(void)
{
    R_PORT6->PDR &= (uint16_t) ~P6_DATA_MASK;
    R_PORT10->PDR &= (uint16_t) ~PA_DATA_MASK;
    s_driving = false;
}

static void pin_write(volatile uint16_t *podr, uint16_t mask, bool phys_high)
{
    if (phys_high) *podr = (uint16_t) (*podr | mask); else *podr = (uint16_t) (*podr & (uint16_t) ~mask);
}

/* ---------------- 状態 ---------------- */
#define MAX_REGIONS      8
/* 提示サイズの上限は持たない(2026-12-07 設計変更):提示は領域を
 * 直接参照して流す。中継機の形 — サイズは中継の制限にならない */

typedef struct { const uint16_t *base; uint32_t capacity, loaded; bool used; } region_slot_t;

static backend_ra8d_cfg_t s_cfg;
static region_slot_t s_regions[MAX_REGIONS];

static volatile uint32_t s_epoch;            /* GPT 折り返し回数 */
static volatile uint64_t s_served_total;     /* 累積供給語数（単調） */
static volatile uint64_t s_serve_base;       /* 現在の提示が始まった
                                              * 時点の累積供給語数 */

/* 保持領域へのコピーは廃止(2026-12-07):提示は領域を直接参照する */
static bool      s_armed;
static uint16_t  s_arm_region;
static uint32_t  s_arm_offset, s_arm_length;
static uint64_t  s_arm_at;                   /* アーミングした予定時刻 */
static volatile bool s_timer_pending;        /* 開始タイマ登録中 */
static volatile bool s_timer_fired;          /* 開始タイマが発火し開始済み */

/* 使用権の競合で遅らせた開始（serve_start が保持し、poll が再試行） */
static bool            s_start_deferred;
static const uint16_t *s_defer_data;
static uint32_t        s_defer_length;
static int64_t         s_defer_sched;

static volatile bool     s_serving;
static uint32_t          s_stall_idx;        /* 滞留検出時点の語位置 */
static volatile bool     s_stalled;
static const uint16_t   *s_cur_data;
static uint32_t          s_cur_length;
static volatile uint32_t s_cur_idx;          /* 次に出す語の位置 */
static uint64_t          s_present_start;
/* 直近の serve_start で実際に始まった提示の開始時刻（論理時刻）。
 * エンジンの実行記録が「信号が始まった時刻」を引くための受け渡し。
 * 開始が使用権競合で遅延した場合は 0（未開始）に戻す */
static uint64_t          s_confirm_start;

static backend_ra8d_status_t s_status;

/* ---------------- 書込み受信（MPU→FPGA） ----------------
 * 信号の読みは drive_word の逆写像。ADDR は A0=P112
 * （PORT1 bit12)、A1–A13 = PORT3 bit0–12 */
uint16_t * backend_ra8d_region_words(uint16_t region)
{
    if (region >= MAX_REGIONS || !s_regions[region].used) return NULL;
    return (uint16_t *) s_regions[region].base;
}

uint16_t backend_ra8d_sample_addr(void)
{
    uint32_t a0 = (R_PORT1->PIDR >> 12) & 1u;
    uint32_t rest = R_PORT3->PIDR & 0x1FFFu;
    return (uint16_t) (a0 | (rest << 1));
}

uint16_t backend_ra8d_sample_data(void)
{
    uint32_t p6 = R_PORT6->PIDR;
    uint32_t pa = R_PORT10->PIDR;
    uint32_t w = ((p6 >> 1) & 0x007Fu) | ((p6 >> 1) & 0x7F00u)
               | ((pa & 1u) << 7) | ((pa & 0x100u) << 7);
    return (uint16_t) w;
}

int backend_ra8d_write_capture(uint16_t * addr_out, uint16_t * data_out)
{
    if (s_driving) { s_status.write_conflicts++; return 0; }
    if (addr_out) *addr_out = backend_ra8d_sample_addr();
    if (data_out) *data_out = backend_ra8d_sample_data();
    s_status.words_captured++;
    return 1;
}

/* WR 割込みの受け口（統合層が登録する）。割込み文脈からは
 * FreeRTOS の API を呼ばない（RD 割込みと同じ規則）。
 * 受け口側の処理はピンの取り込みと FIFO への投入まで */
static void (* s_write_sink)(void);

void backend_ra8d_set_write_sink(void (* sink)(void))
{
    s_write_sink = sink;
}

void wr_irq_callback(external_irq_callback_args_t *p_args)
{
    (void) p_args;
    if (s_write_sink != NULL) s_write_sink();
}


/* 提示完了カウンタ（方式(a)、2026-11-14 決定）。
 * 書込みは RD 割込みのみ、読出しは engine_task のみ。
 * 単調増加のため、1 ティック内に複数の完了があっても
 * 差分で取りこぼさない。割込み文脈からは FreeRTOS の
 * API を直接・間接に一切呼ばない（IPL 2 のまま規則に
 * 適合させるための方式）。volatile はコンパイラに対する
 * 可視性の指定であり、それ自体は排他や同期を保証しない。
 * 本カウンタが安全なのは、自然な配置の 32 ビット値への
 * 単一書込み者・単一読出し者という構造による。キャッシュ
 * 属性を含む最終確認は FSP プロジェクト側で行う（U-T5）。 */
static volatile uint32_t s_complete_count;

static volatile uint64_t s_hc_req_stamp;     /* 要求エッジの生カウンタ */

/* ---------------- 時刻（GPT32＋エポック拡張、P-61） ---------------- */
static uint32_t gpt_raw(void)
{
    timer_status_t st;
    (void) R_GPT_StatusGet(&g_logic_timer_ctrl, &st);
    return st.counter;
}

static uint64_t ra8d_now64(void *ctx)
{
    (void) ctx;
    uint32_t hi1, hi2, lo;
    do {
        hi1 = s_epoch;
        lo = gpt_raw();
        hi2 = s_epoch;
    } while (hi1 != hi2);
    return ((uint64_t) hi1 << 32) | lo;
}

void logic_timer_callback(timer_callback_args_t *p_args)
{
    if (p_args->event == TIMER_EVENT_CYCLE_END) s_epoch++;
}


/* ---------------- 提示通過時間の実測（2026-12-07） ----------------
 * serve_start が s_present_start へ記録した開始時刻（GPT論理時刻）と、
 * serve_advance の完了分岐での時刻との差を、提示1回の通過時間として
 * 記録する。読み手のペース（スタブ／RD）で進んだ実測であり、仕様値
 * からの換算ではない。GPT は生成設定で 0xFFFFFFFF カウント＝
 * 35.791394125 秒、すなわち 120 MHz（1カウント≒8.33 ns）。 */
#define BE_TIMING_MAX 32u   /* 2026-12-07: 30回測定のため 24→32 */
volatile uint32_t g_be_timing_count     __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint32_t g_be_timing_last      __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint32_t g_be_timing_max       __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint64_t g_be_timing_total     __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint32_t g_be_timing_durations[BE_TIMING_MAX]
    __attribute__((section(".dtcm_bss"), aligned(8)));
/* 内訳(2026-12-07 追加):開始→先頭語の消費まで(wake)と、
 * 先頭語の消費→完了まで(drain)を分けて記録する。スタブ環境の
 * オーバーヘッド(タスク起床と通知)が wake 側に、語ごとの処理が
 * drain 側に現れる。serve_advance はスタブ経路と RD 経路の共通路
 * なので、初回の serve_advance で wake を確定させる */
volatile uint32_t g_be_timing_wake[BE_TIMING_MAX]
    __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint32_t g_be_timing_drain[BE_TIMING_MAX]
    __attribute__((section(".dtcm_bss"), aligned(8)));
static bool     s_timing_first_done;
static uint64_t s_timing_wake_val;

static void timing_record(void)
{
    uint64_t dur = ra8d_now64(NULL) - s_present_start;
    uint32_t d32 = (dur > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t) dur;
    if (g_be_timing_count < BE_TIMING_MAX)
    {
        g_be_timing_durations[g_be_timing_count] = d32;
        g_be_timing_wake[g_be_timing_count] =
            (uint32_t) (s_timing_wake_val & 0xFFFFFFFFull);
        g_be_timing_drain[g_be_timing_count] =
            (uint32_t) ((dur - s_timing_wake_val) & 0xFFFFFFFFull);
    }
    g_be_timing_count++;
    g_be_timing_last = d32;
    if (d32 > g_be_timing_max)
    {
        g_be_timing_max = d32;
    }
    g_be_timing_total += dur;
}

/* ---------------- 従動供給（RD割込み） ----------------
 * RD はアクティブロー（仮置き）。相手が RD を解除したエッジで
 * 「1語読まれた」と数え、次の語を先行して駆動する（プリドライブ
 * 方式）。最後の語が読まれたら FLAG を落として完了とする。
 * 進行処理は serve_advance へ切り出し、スタブ受信
 * （backend_ra8d_stub_take）と共用する */
static void serve_advance(void)
{
    if (!s_serving) return;
    if (!s_timing_first_done)
    {
        s_timing_first_done = true;
        s_timing_wake_val = ra8d_now64(NULL) - s_present_start;
    }
    s_served_total++;
    s_status.words_served++;
    s_cur_idx++;
    if (s_status.flag_state == 1)
    {
        s_status.flag_state = 2;   /* 先頭語が読まれた：READY → SERVING */
    }
    if (s_cur_idx >= s_cur_length)
    {
        /* 完了：解放はデータピンをハイZへ戻してから FLAG を落とす
         * （使用権の順序、rt-engine-design §5） */
        data_pins_input();
        pin_write(&R_PORT5->PODR, PORT5_NOTIFY, s_cfg.notify_active_low);
        s_serving = false;
        s_stalled = false;
        s_status.presents_completed++;
        s_status.flag_state = 0;
        /* 完了はカウンタへ記録するだけとし、通知はしない。
         * engine_task が最大 1 ティック周期で検出する。
         * この遅延は完了後のタスク処理にのみ及び、RD の
         * 従動処理や周期イベントの発生時刻には影響しない。 */
        s_complete_count++;
        timing_record();
    }
    else
    {
        drive_word(s_cur_data[s_cur_idx]);
    }
}

/* スタブ受信モード（BUSSIM_RX_STUB 用）。有効の間、読み手は
 * RA8D 内のスタブだけとする（実機で受信側が唯一の読み手で
 * ある形と同じ）。RD 割込みは進行させない：バス上の語は
 * スタブが取り込むまで保持され、対抗側が RD を駆動しても
 * 提示は進まない */
static bool s_stub_mode;

void backend_ra8d_set_stub_mode(bool on)
{
    s_stub_mode = on;
}

void rd_irq_callback(external_irq_callback_args_t *p_args)
{
    (void) p_args;
    if (s_stub_mode) return;
    serve_advance();
}

/* ---------------- スタブ受信（BUSSIM_RX_STUB 用） ----------------
 * RA8D 内の別スレッド（rx_stub）が対抗受信機の代わりにバスを
 * 読むための受け口。提示中の語をデータピンの現在値
 * （backend_ra8d_sample_data、PIDR の読み）として返し、RD 解除
 * エッジと同じ進行処理（serve_advance）で次語へ進める。データ
 * は実ピンを経由するが、RD エッジだけは本関数が代行する。
 * 実対抗が RD を駆動する構成では使わないこと（取り込みが
 * 二重になる）。戻り値：1＝1語取り込んだ、0＝提示なし */
void backend_ra8d_debug_state(int * serving, uint32_t * idx, int * driving)
{
    if (serving) *serving = s_serving ? 1 : 0;
    if (idx) *idx = s_cur_idx;
    if (driving) *driving = s_driving ? 1 : 0;
}

int backend_ra8d_stub_take(uint16_t * word_out)
{
    if (!s_serving) return 0;
    if (word_out) *word_out = backend_ra8d_sample_data();
    serve_advance();
    return 1;
}

/* ---------------- ヘルスチェック ---------------- */
void hc_resp_timer_callback(timer_callback_args_t *p_args)
{
    if (p_args->event == TIMER_EVENT_CYCLE_END)
        pin_write(&R_PORT5->PODR, PORT5_HCRESP, false);
}

void hc_irq_callback(external_irq_callback_args_t *p_args)
{
    (void) p_args;
    uint32_t t0 = gpt_raw();
    pin_write(&R_PORT5->PODR, PORT5_HCRESP, true);
    (void) R_GPT_Start(&g_hc_timer_ctrl);   /* ワンショットで打ち切り */
    uint32_t lat = gpt_raw() - t0;
    s_status.hc_requests++;
    if (lat > s_status.hc_max_isr_latency) s_status.hc_max_isr_latency = lat;
    s_hc_req_stamp = t0;
}

/* ---------------- 自律開始（開始タイマ） ----------------
 * アーミング＝データの事前準備＋予定時刻のタイマ登録。
 * 信号の開始（第0語の駆動と FLAG 送出）は、予定時刻に開始タイマの
 * 発火割込みから行う。エンジンタスクの起床遅延は開始時刻に影響しない。
 * 開始後の語送りは従来どおり RD 割込みが担う。 */
/* sched >= 0 のとき、その予定時刻に対する開始誤差を符号つきで
 * 記録する（早発は start_early_max、遅延は start_late_max）。
 * 絶対値だけでは早発と遅延を識別できないため分けて持つ。 */
static void serve_start(const uint16_t *data, uint32_t length, int64_t sched)
{
    /* 使用権の順序（rt-engine-design §5、評価サンプル claim-r1／r2
     * で机上確立した形）：宣言（NOTIFY）を先に立て、相手の状態を
     * 確認してから駆動する。相手が書込み中（WR アクティブ）なら
     * 宣言を取り下げ、開始を遅らせる。データは保持したまま、
     * backend_ra8d_poll が WR の非活性を見て再試行する。解放側の
     * 順序（ハイZ → FLAG 解除）は serve_advance の完了処理と
     * ra8d_present_clear が担う。 */
    /* 提示パラメータは、供給中フラグと宣言（NOTIFY の駆動）より
     * 先に格納する。FLAG の変化を見た相手の RD エッジが割込みで
     * serve_advance を呼ぶため、パラメータの格納が宣言より後にあると、
     * その窓で割り込んだ serve_advance が長さ 0 の提示として
     * 完了分岐に入ってしまう（2026-12-06、run13〜15 で実機確認）。
     * 供給中フラグは宣言より先に立てる。FLAG の変化を割込みで
     * 受ける受信側（実機の IRQ2、スタブの IRQ2）が、エッジの時点で
     * 供給中であることを前提に読むため。宣言を取り下げる（遅延）
     * 場合は元へ戻す */
    s_serve_base = s_served_total;   /* 完了判定の基準は開始時点 */
    s_cur_data = data;
    s_cur_length = length;
    s_cur_idx = 0;
    s_serving = true;
    s_stalled = false;
    s_status.flag_state = 1;   /* READY：解放済み・未読（FLAGはアサート済み） */
    pin_write(&R_PORT5->PODR, PORT5_NOTIFY, !s_cfg.notify_active_low);
    if (wr_active())
    {
        pin_write(&R_PORT5->PODR, PORT5_NOTIFY, s_cfg.notify_active_low);
        s_serving = false;
        s_status.flag_state = 0;
        s_defer_data = data;
        s_defer_length = length;
        s_defer_sched = sched;
        s_start_deferred = true;
        s_confirm_start = 0;   /* まだ始まっていない */
        s_status.claim_defers++;
        return;
    }
    s_start_deferred = false;
    s_timing_first_done = false;
    s_timing_wake_val = 0;
    drive_word(data[0]);                    /* 先行駆動 */
    data_pins_output();
    s_present_start = ra8d_now64(NULL);
    s_confirm_start = s_present_start;
    if (sched >= 0)
    {
        int64_t err = (int64_t) s_present_start - sched;
        if (err > 0)
        {
            if ((uint64_t) err > s_status.start_late_max)
                s_status.start_late_max = (err > 0xFFFFFFFFll) ? 0xFFFFFFFFu
                                                               : (uint32_t) err;
        }
        else if (err < 0)
        {
            uint64_t mag = (uint64_t) (-err);
            if (mag > s_status.start_early_max)
                s_status.start_early_max = (mag > 0xFFFFFFFFull) ? 0xFFFFFFFFu
                                                                 : (uint32_t) mag;
        }
    }
    s_status.presents_started++;
}

static void start_timer_cancel(void)
{
    if (s_timer_pending)
    {
        (void) R_GPT_Stop(&g_start_timer_ctrl);
        s_timer_pending = false;
    }
    s_timer_fired = false;
}

/* 予定時刻 at までの残りカウントをワンショット登録する。
 * g_start_timer は g_logic_timer と同一クロック前提（backend_ra8d.h）。 */
static bool start_timer_program(uint64_t at, uint64_t now)
{
    uint64_t delta = at - now;
    if (delta == 0 || delta > 0x7FFFFFFFull) return false;
    (void) R_GPT_Stop(&g_start_timer_ctrl);
    if (R_GPT_PeriodSet(&g_start_timer_ctrl, (uint32_t) delta) != FSP_SUCCESS)
        return false;
    if (R_GPT_Start(&g_start_timer_ctrl) != FSP_SUCCESS) return false;
    s_timer_pending = true;
    return true;
}

void start_timer_callback(timer_callback_args_t *p_args)
{
    if (p_args->event != TIMER_EVENT_CYCLE_END) return;
    if (!s_timer_pending || !s_armed) return;   /* 取消済みなら開始しない */
    s_timer_pending = false;
    s_timer_fired = true;
    s_status.timer_starts++;
    serve_start(s_regions[s_arm_region].base + s_arm_offset,
                s_arm_length, (int64_t) s_arm_at);
}

/* ---------------- backend_t 実装 ---------------- */
static int ra8d_present_arm(void *ctx, uint16_t region, uint32_t offset,
                            uint32_t length, uint64_t at)
{
    (void) ctx;
    if (region >= MAX_REGIONS || !s_regions[region].used) return -1;
    if (length == 0) return -1;
    if (offset + length > s_regions[region].loaded)
    {
        s_status.arm_rejected++;
        return -1;   /* 未到着：エンジンが次の step で再試行する */
    }
    s_armed = true;
    s_start_deferred = false;   /* 新しいアーミングが前の遅延開始に優先する */
    s_arm_region = region;
    s_arm_offset = offset;
    s_arm_length = length;
    s_arm_at = at;
    s_timer_fired = false;
    /* 予定時刻をタイマへ登録する（信号開始の自律化）。
     * 登録できない場合はエンジンの確定呼び出しで開始する従来経路に
     * 委ね、arm_timer_reject に記録する。 */
    uint64_t now = ra8d_now64(NULL);
    if (at > now)
    {
        if (!start_timer_program(at, now)) s_status.arm_timer_reject++;
    }
    else
    {
        start_timer_cancel();   /* 旧アーミングの残りタイマを消す */
    }
    return 0;
}

static void ra8d_present(void *ctx, uint16_t region, uint32_t offset, uint32_t length)
{
    (void) ctx;
    if (s_armed && region == s_arm_region && offset == s_arm_offset &&
        length == s_arm_length)
    {
        if (s_timer_fired)
        {
            /* 予定時刻にタイマ割込みが開始済み。確定は記録のみで、
             * 供給の進行と完了検出は RD 割込み＋ served_total が担う */
            s_armed = false;
            s_timer_fired = false;
            return;
        }
        start_timer_cancel();   /* 発火直前の確定ならタイマを止めて即時開始 */
        s_armed = false;
        s_status.imm_starts++;
        serve_start(s_regions[region].base + offset, length,
                    (int64_t) s_arm_at);
        return;
    }
    /* アーミング無しの確定：その場で取り込む（タイミング保証は弱い） */
    s_status.arm_miss++;
    if (region >= MAX_REGIONS || !s_regions[region].used ||
        offset + length > s_regions[region].capacity)
        return;
    s_armed = false;
    serve_start(s_regions[region].base + offset, length, -1);
    /* 予定時刻の対応付けなし */
}

static uint64_t ra8d_present_started_at(void *ctx)
{
    (void) ctx;
    return s_confirm_start;
}

static void ra8d_present_clear(void *ctx)
{
    (void) ctx;
    start_timer_cancel();
    s_confirm_start = 0;
    s_start_deferred = false;   /* 遅らせた開始も取り消す */
    if (s_serving)
    {
        /* 解放の順序：ハイZへ戻してから FLAG を落とす */
        data_pins_input();
        pin_write(&R_PORT5->PODR, PORT5_NOTIFY, s_cfg.notify_active_low);
        s_serving = false;
        s_stalled = false;
        s_status.flag_state = 0;
    }
    s_armed = false;
}

static uint64_t ra8d_served_total(void *ctx)
{
    (void) ctx;
    return s_served_total;
}

static uint64_t ra8d_present_base(void *ctx)
{
    (void) ctx;
    return s_serve_base;
}

static void ra8d_irq_set(void *ctx, int line, int value)
{
    (void) ctx;
    bool assert_line = (value != 0);
    switch (line)
    {
    case RA8D_LINE_SECTOR: {
        bool phys = s_cfg.sector_active_low ? !assert_line : assert_line;
        pin_write(&R_PORT2->PODR, PORT2_SECTOR, phys);
        break;
    }
    case RA8D_LINE_NOTIFY: {
        bool phys = s_cfg.notify_active_low ? !assert_line : assert_line;
        pin_write(&R_PORT5->PODR, PORT5_NOTIFY, phys);
        break;
    }
    case RA8D_LINE_HC_RESP:
        pin_write(&R_PORT5->PODR, PORT5_HCRESP, assert_line);
        break;
    default:
        break;
    }
}

/* ---------------- 公開API ---------------- */
void backend_ra8d_cfg_defaults(backend_ra8d_cfg_t *cfg)
{
    cfg->notify_active_low = true;
    cfg->sector_active_low = false;
    cfg->stall_timeout = 1000000;   /* 1 MHz 換算で1秒相当。実単位はGPT設定に従う */
    cfg->hc_pulse = 1200;           /* 120 MHz で 10 µs 相当 */
}

int backend_ra8d_region_define(uint16_t region, const uint16_t *base, uint32_t capacity_words)
{
    if (region >= MAX_REGIONS || base == NULL) return -1;
    s_regions[region].base = base;
    s_regions[region].capacity = capacity_words;
    s_regions[region].loaded = 0;
    s_regions[region].used = true;
    return 0;
}

int backend_ra8d_region_set_loaded(uint16_t region, uint32_t loaded_words)
{
    if (region >= MAX_REGIONS || !s_regions[region].used) return -1;
    if (loaded_words > s_regions[region].capacity) return -1;
    s_regions[region].loaded = loaded_words;
    return 0;
}

uint32_t backend_ra8d_completion_count(void)
{
    return s_complete_count;
}

uint64_t backend_ra8d_now_counts(void)
{
    return ra8d_now64(NULL);
}

void backend_ra8d_poll(void)
{
    /* 使用権の競合で遅らせた開始の再試行。WR が非活性に戻って
     * いれば、保持したデータで開始する（serve_start が再確認する） */
    if (s_start_deferred && !wr_active())
    {
        const uint16_t *d = s_defer_data;
        uint32_t l = s_defer_length;
        int64_t sc = s_defer_sched;
        s_start_deferred = false;
        serve_start(d, l, sc);
    }
    if (s_serving && !s_stalled && s_cfg.stall_timeout > 0 &&
        ra8d_now64(NULL) - s_present_start > s_cfg.stall_timeout)
    {
        /* FLAG滞留：データは保持したまま、イベントとして記録する
         * だけで状態は変えない（rt-engine-design §5。既設FPGAも
         * データを保持するはずであり、模擬側が勝手に落とすと
         * 負荷条件が変わるため） */
        s_stalled = true;
        s_stall_idx = s_cur_idx;
        s_status.stall_events++;
    }
    if (s_serving && s_stalled && s_cur_idx != s_stall_idx)
    {
        s_stalled = false;   /* 滞留の検出後に読みが進んだ＝再開した */
    }
}

void backend_ra8d_status(backend_ra8d_status_t *out) { *out = s_status; }

/* 初期化失敗の記録（監査 P-3）。最初の失敗だけを保持する */
static backend_ra8d_init_error_t s_init_error;

static fsp_err_t init_chk(int api, int instance, fsp_err_t e)
{
    if (e != FSP_SUCCESS && !s_init_error.failed)
    {
        s_init_error.failed   = 1;
        s_init_error.api      = api;
        s_init_error.instance = instance;
        s_init_error.err      = (int) e;
    }
    return e;
}

int backend_ra8d_init_status(void)
{
    return s_init_error.failed ? s_init_error.err : 0;
}

void backend_ra8d_init_error(backend_ra8d_init_error_t *out)
{
    *out = s_init_error;
}

void backend_ra8d_init(const backend_ra8d_cfg_t *cfg, backend_t *out)
{
    if (cfg != NULL) s_cfg = *cfg;
    else backend_ra8d_cfg_defaults(&s_cfg);
    memset(s_regions, 0, sizeof(s_regions));
    memset(&s_status, 0, sizeof(s_status));
    /* 実行時状態も全て初期化する（再初期化時に前回のアーミングや
     * 供給状態を持ち越すと、別セッションの提示を「開始済み」と
     * 誤認する。実機では電源投入時に静的初期化されるが、
     * init の契約として明示する） */
    s_epoch = 0;
    s_served_total = 0;
    s_serve_base = 0;
    s_armed = false;
    s_timer_pending = false;
    s_timer_fired = false;
    s_start_deferred = false;
    s_defer_data = NULL;
    s_defer_length = 0;
    s_defer_sched = -1;
    s_serving = false;
    s_stalled = false;
    s_driving = false;
    s_stall_idx = 0;
    s_cur_data = NULL;
    s_cur_length = 0;
    s_cur_idx = 0;
    s_present_start = 0;
    s_confirm_start = 0;
    s_complete_count = 0;
    s_write_sink = NULL;

    data_pins_input();
    pin_write(&R_PORT5->PODR, PORT5_NOTIFY, s_cfg.notify_active_low);
    pin_write(&R_PORT5->PODR, PORT5_HCRESP, false);
    pin_write(&R_PORT2->PODR, PORT2_SECTOR, s_cfg.sector_active_low);

    /* FSP 初期化（監査 P-3 の修正）：戻りを 1 件ずつ確認し、
     * 最初の失敗を s_init_error に記録して後続の呼出しを全て
     * 打ち切る。成功時の呼出し順序・回数は従来と同一。
     * 失敗時に初期化済みのリソースは保持したまま異常状態に
     * 留まる（ロールバックしない）。通常動作へ進むかどうかは
     * 呼び出し側が backend_ra8d_init_status() で判断する */
    s_init_error = (backend_ra8d_init_error_t) { 0, RA8D_INIT_API_NONE,
                                                 RA8D_INST_NONE, 0 };
    fsp_err_t fe = FSP_SUCCESS;
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_LOGIC_TIMER,
        R_GPT_Open(&g_logic_timer_ctrl, &g_logic_timer_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_LOGIC_TIMER,
        R_GPT_CallbackSet(&g_logic_timer_ctrl, logic_timer_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_START, RA8D_INST_LOGIC_TIMER,
        R_GPT_Start(&g_logic_timer_ctrl));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_HC_TIMER,
        R_GPT_Open(&g_hc_timer_ctrl, &g_hc_timer_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_HC_TIMER,
        R_GPT_CallbackSet(&g_hc_timer_ctrl, hc_resp_timer_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_PERIODSET, RA8D_INST_HC_TIMER,
        R_GPT_PeriodSet(&g_hc_timer_ctrl, s_cfg.hc_pulse));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_START_TIMER,
        R_GPT_Open(&g_start_timer_ctrl, &g_start_timer_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_START_TIMER,
        R_GPT_CallbackSet(&g_start_timer_ctrl, start_timer_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_EXT_IRQ_RD,
        R_ICU_ExternalIrqOpen(&g_ext_irq_rd_ctrl, &g_ext_irq_rd_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_EXT_IRQ_RD,
        R_ICU_ExternalIrqCallbackSet(&g_ext_irq_rd_ctrl, rd_irq_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_ENABLE, RA8D_INST_EXT_IRQ_RD,
        R_ICU_ExternalIrqEnable(&g_ext_irq_rd_ctrl));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_EXT_IRQ_HC,
        R_ICU_ExternalIrqOpen(&g_ext_irq_hc_ctrl, &g_ext_irq_hc_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_EXT_IRQ_HC,
        R_ICU_ExternalIrqCallbackSet(&g_ext_irq_hc_ctrl, hc_irq_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_ENABLE, RA8D_INST_EXT_IRQ_HC,
        R_ICU_ExternalIrqEnable(&g_ext_irq_hc_ctrl));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_OPEN, RA8D_INST_EXT_IRQ_WR,
        R_ICU_ExternalIrqOpen(&g_ext_irq_wr_ctrl, &g_ext_irq_wr_cfg));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_CALLBACKSET, RA8D_INST_EXT_IRQ_WR,
        R_ICU_ExternalIrqCallbackSet(&g_ext_irq_wr_ctrl, wr_irq_callback, NULL, NULL));
    if (fe == FSP_SUCCESS) fe = init_chk(RA8D_INIT_API_ENABLE, RA8D_INST_EXT_IRQ_WR,
        R_ICU_ExternalIrqEnable(&g_ext_irq_wr_ctrl));
    (void) fe;

    out->now64 = ra8d_now64;
    out->present_arm = ra8d_present_arm;
    out->present = ra8d_present;
    out->present_clear = ra8d_present_clear;
    out->served_total = ra8d_served_total;
    out->present_base = ra8d_present_base;
    out->present_started_at = ra8d_present_started_at;
    out->irq_set = ra8d_irq_set;
    out->ctx = NULL;
}
