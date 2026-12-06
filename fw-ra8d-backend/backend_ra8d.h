/*
 * backend_ra8d.h -- AP-RA8D-0A 実バスバックエンド（fw-engine の backend_t 実装）
 *
 * 設計の正本：rt-engine-design.md（従動供給・優先度・FLAG状態機械）、
 * hardware-confirmation-2026-11-13.md（ピン割当・JP1・SDRAM）。
 *
 * FSP 側に必要なインスタンス（configuration.xml で用意すること）：
 *   g_logic_timer : GPT32、フリーラン（周期＝最大）、now64 の時計
 *   g_hc_timer    : GPT、ワンショット（HC応答パルスの打ち切り用）
 *   g_start_timer : GPT、ワンショット。g_logic_timer と同一クロック
 *                   （ソース／分周）にすること。アーミング時に予定時刻
 *                   までのカウントを登録し、発火割込みから信号開始を
 *                   自律実行する（エンジンタスクの起床に依存しない）
 *   g_ext_irq_rd  : 外部割込み。RD（PA01）に割当可能なチャネル。
 *                   トリガは RD 解除エッジ（アクティブローなら立上がり）
 *   g_ext_irq_hc  : 外部割込み。HC要求（P001＝IRQ7）
 *   g_ext_irq_wr  : 外部割込み。WR（PA10＝IRQ4、CN1.41。基板マニュアル
 *                   AP-RA8D-0A V1.0 の I/O 端子割り当て表による）。
 *                   トリガは WR の立ち下がり（本ベンチの書込み手順、
 *                   インターフェース仕様書 §4.4.2）
 * ピン設定：A/D ラインは GPIO（入力で起動）、データラインの方向は
 * 本バックエンドが提示中だけ出力に切り替える。JP1 は開放（SDRAM切離し）。
 *
 * 仮置き（実機で確定する）：
 *   極性（P-07）は cfg で変更可能。RD の割込み可否は U-T4。
 */
#ifndef SIM_BACKEND_RA8D_H
#define SIM_BACKEND_RA8D_H

#include "engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 論理ライン番号（engine の IRQ_SET の aux と対応） */
#define RA8D_LINE_SECTOR   0   /* P206 (CN2.35) */
#define RA8D_LINE_NOTIFY   1   /* P509 (CN2.18)。FLAG／IRQ2 兼用（P-13 仮置き） */
#define RA8D_LINE_HC_RESP  2   /* P510 (CN2.17) */

typedef struct
{
    bool     notify_active_low;  /* P-07 仮置き：負論理 */
    bool     sector_active_low;  /* P-19 仮置き：正論理 */
    uint32_t stall_timeout;      /* FLAG滞留とみなす時間（論理カウント） */
    uint32_t hc_pulse;           /* HC応答パルス幅（GPTカウント） */
} backend_ra8d_cfg_t;

typedef struct
{
    uint32_t presents_started;
    uint32_t presents_completed;
    uint32_t words_served;
    uint32_t stall_events;       /* 滞留に入った回数（データは保持） */
    uint32_t words_captured;     /* 書込み取り込みで得た語数 */
    uint32_t write_conflicts;    /* 提示中（駆動中）の書込み競合数 */
    uint32_t claim_defers;       /* 開始時に相手の書込みと重なり、宣言を
                                  * 取り下げて開始を遅らせた回数 */
    uint32_t arm_rejected;       /* 未ロード範囲へのアーミング要求 */
    uint32_t arm_miss;           /* アーミング無しで確定した提示 */
    uint32_t timer_starts;       /* 開始タイマの発火で自律開始した回数 */
    uint32_t imm_starts;         /* アーミング済みを即時開始経路で開始した回数 */
    uint32_t arm_timer_reject;   /* タイマ登録できずエンジン確定開始に委ねた回数 */
    uint32_t start_late_max;     /* 予定より遅い開始の最大（論理カウント、実機測定用） */
    uint32_t start_early_max;    /* 予定より早い開始の最大（同上。早発と遅延は分けて記録） */
    uint32_t hc_requests;
    uint32_t hc_max_isr_latency; /* 要求エッジ→応答開始（GPTカウント） */
    int      flag_state;         /* FLAG状態機械（rt-engine-design §5）：
                                  * 0=EMPTY 1=READY（解放済み・未読、FLAG
                                  * アサート） 2=SERVING（読出中）。
                                  * 滞留はイベント記録のみで状態は変えない
                                  * ため 3 は使わない（値域の名残） */
} backend_ra8d_status_t;

/* 既定値で cfg を埋める */
void backend_ra8d_cfg_defaults(backend_ra8d_cfg_t *cfg);

/* 初期化して backend_t を得る。FSP インスタンスの Open もここで行う */
void backend_ra8d_init(const backend_ra8d_cfg_t *cfg, backend_t *out);

/* ---- 初期化失敗の識別（監査 P-3 の修正） ----
 * backend_ra8d_init は FSP 呼出しの戻りを集約し、最初の失敗で
 * 後続の呼出しを打ち切る。失敗した API・対象インスタンス・
 * FSP 戻り値はここに残り、読み出して識別できる。
 * 失敗時に初期化済みのリソースはそのまま保持する（ロール
 * バックはしない）が、状態は異常のまま留まり、呼び出し側
 * （sim_app_init）は失敗を返して通常動作へ進ませない */
enum
{
    RA8D_INIT_API_NONE        = 0,
    RA8D_INIT_API_OPEN        = 1,
    RA8D_INIT_API_CALLBACKSET = 2,
    RA8D_INIT_API_START       = 3,
    RA8D_INIT_API_PERIODSET   = 4,
    RA8D_INIT_API_ENABLE      = 5
};
enum
{
    RA8D_INST_NONE         = -1,
    RA8D_INST_LOGIC_TIMER  = 0,   /* GPT0 */
    RA8D_INST_HC_TIMER     = 1,   /* GPT2 */
    RA8D_INST_START_TIMER  = 2,   /* GPT1 */
    RA8D_INST_EXT_IRQ_RD   = 3,   /* ICU ch1 (P508) */
    RA8D_INST_EXT_IRQ_HC   = 4,   /* ICU ch7 (P001) */
    RA8D_INST_EXT_IRQ_WR   = 5    /* ICU ch4 (PA10) */
};
typedef struct
{
    int failed;     /* 0 = 全て成功、1 = 失敗あり */
    int api;        /* RA8D_INIT_API_*（失敗した呼出しの種別） */
    int instance;   /* RA8D_INST_*（失敗した対象） */
    int err;        /* FSP の戻り値（fsp_err_t） */
} backend_ra8d_init_error_t;

/* 0 = 初期化成功。それ以外は失敗した FSP 呼出しの戻り値 */
int  backend_ra8d_init_status(void);
void backend_ra8d_init_error(backend_ra8d_init_error_t *out);

/* データ領域の登録（アプリ／プロトコル層がロード管理と対で呼ぶ） */
int backend_ra8d_region_define(uint16_t region, const uint16_t *base, uint32_t capacity_words);
int backend_ra8d_region_set_loaded(uint16_t region, uint32_t loaded_words);

/* 提示完了時に ISR 文脈から呼ばれるコールバック（FreeRTOS 通知等） */
/* 提示完了カウンタの現在値（方式(a)）。
 * RD 割込みが最終ワードで加算し、タスク側が差分で完了を
 * 検出する。割込み文脈からのコールバック通知は行わない。 */
uint32_t backend_ra8d_completion_count(void);
uint64_t backend_ra8d_now_counts(void);   /* 論理タイマの現在値 */

/* エンジンタスクから周期的に呼ぶ：FLAG滞留の検出と記録 */
void backend_ra8d_poll(void);

/* ---- 書込み受信（MPU→FPGA 方向。writepath-txn-design v1.0） ----
 * sample_addr：ADDR（A0=P112、A1–A13=PORT3 bit0–12）の現在値。
 * sample_data：DATA の現在値（入力方向のときのみ意味を持つ）。
 * write_capture：駆動中でなければ addr/data を取り込んで 1、
 * 駆動中（提示中）なら競合として数えて 0 を返す。
 * 取り込みの契機は WR 割込み（g_ext_irq_wr）で、本ベンチの
 * 書込み手順はインターフェース仕様書 §4.4.2 で定めた
 * （WR 立ち下がりで取り込む）。既設 FPGA の書込みサイクル
 * そのもの（HW-10）は資料未入手のまま未確定であり、上記は
 * 本ベンチの形である。
 * set_write_sink：WR 割込みから呼ぶ受け口を登録する。
 * 受け口は割込み文脈で安全な処理（ピンの取り込みと FIFO への
 * 投入まで）に限る。統合層（sim_app）が初期化時に登録する */
/* 領域の実体ポインタ（統合層が応答バッファを参照するため） */
uint16_t * backend_ra8d_region_words(uint16_t region);

uint16_t backend_ra8d_sample_addr(void);
uint16_t backend_ra8d_sample_data(void);
/* スタブ受信用：提示中の1語をデータピンの現在値で取り込み、
 * RD 解除エッジと同じ進行処理で次語へ進める。実対抗が RD を
 * 駆動する構成では使わない */
int      backend_ra8d_stub_take(uint16_t * word_out);
void     backend_ra8d_set_stub_mode(bool on);
void     backend_ra8d_debug_state(int * serving, uint32_t * idx, int * driving);
int      backend_ra8d_write_capture(uint16_t * addr_out,
                                    uint16_t * data_out);
void     backend_ra8d_set_write_sink(void (* sink)(void));

void backend_ra8d_status(backend_ra8d_status_t *out);

#ifdef __cplusplus
}
#endif

#endif /* SIM_BACKEND_RA8D_H */
