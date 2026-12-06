/*
 * seq_validate.h - PC側静的検証器（段階4）
 *
 * validation-rules.md を正本とし、未実装だった規則のうち
 * V-204／V-205（プロファイルのロード時検証、bus-profile-spec
 * §5）／V-206／V-305／V-306／V-307／V-308 の静的・準静的部分を
 * 実装する。規則の文面は変更していない。対応は各関数の
 * コメントと stage4 報告に明記する。
 *
 * 実機でしか判定できない部分（V-204 の実波形、V-306 の実間隔、
 * V-307 の開始誤差実績、V-308 の滞留実績）は、静的検証では
 * 合格にせず、測定項目として区別する。
 *
 * パラメータ（プロファイルのタイミング値、常駐上限、
 * 対向機条件）はすべて入力で受ける。コードに固定しない
 * （BUS-16 のタイミング実値は U-T1 で確定する）。
 */
#ifndef SEQ_VALIDATE_H
#define SEQ_VALIDATE_H

#include "../fw-engine/engine.h"

typedef enum { VF_ERROR = 0, VF_WARNING = 1, VF_INFO = 2 } vf_sev_t;

typedef struct {
    char     rule[8];      /* "V-305" 等 */
    vf_sev_t sev;
    uint32_t ev_index;     /* 対象イベント（全体通し）。無関係なら UINT32_MAX */
    char     detail[160];
} vf_t;

typedef struct {
    /* 対象シーケンス群（descs[i].events が有効なこと） */
    const seq_desc_t * descs;
    uint32_t n_descs;
    uint32_t total_words;         /* 領域データ総語数 */
    /* V-305 */
    uint32_t resident_event_cap;  /* 常駐上限（件） */
    uint32_t stream_region_bytes; /* 列領域（バイト） */
    int      streaming_supported; /* 逐次補充の仕組みが実装済みか */
    uint32_t stream_window_words; /* 逐次補充の窓（語） */
    double   stream_rate_words_per_us; /* 補充スループット */
    /* V-204 / V-306（プロファイル値。未確定なら呼び出し側が仮値を明示） */
    uint32_t profile_setup_us;        /* 同一信号の最小操作間隔（構造） */
    uint32_t backend_min_interval_us; /* バックエンドの最小処理間隔 */
    /* V-307 */
    uint32_t arm_lead_us;
    /* V-306準静的 / V-308 の対向機モデル（0 = 条件なし） */
    double   peer_rate_words_per_us;  /* 読取レート（語/µs） */
    uint32_t peer_response_delay_us;  /* 応答遅延（µs） */
    uint32_t step_us;                 /* 実行ステップの時間粒度（µs。
                                       * エンジンの開始時刻はこの格子に
                                       * 切り上がる。0 = 連続モデル） */
    uint32_t late_tol_us;             /* 期限（遅延許容） */
    uint32_t scan_us;                 /* 密度窓の基準（1スキャン） */
} sv_input_t;

typedef struct {
    uint32_t n_errors;
    uint32_t n_warnings;
    /* V-308／V-306準静的モデルの結果（対向機条件がある場合） */
    int      model_valid;
    uint32_t model_max_queue;
    int64_t  model_max_delay;
    uint32_t model_late_count;
    uint64_t model_total_wait;
} sv_summary_t;

/* 検証を実行し、所見を out へ（最大 out_cap 件）。
 * 戻り値は所見の総数（out_cap を超えた分も数える）。 */
uint32_t seq_validate(const sv_input_t * in, vf_t * out, uint32_t out_cap,
                      sv_summary_t * summary);

/* ---- V-205：プロファイル＋バインディングのロード時検証 ---- */

typedef enum {
    BIND_GPIO_OUT = 0,  /* GPIO 出力 */
    BIND_GPIO_IN,       /* GPIO 入力 */
    BIND_IRQ_IN,        /* 外部割込み入力（ICU が要る） */
    BIND_GPT_OUT,       /* GPT ハードウェア出力（GTIOC が要る） */
    BIND_BUS_OUT,       /* データバス（双方向 GPIO） */
    BIND_BUS_IN         /* アドレスバス（入力 GPIO） */
} bind_func_t;

typedef struct {
    const char * signal;   /* 論理信号名 */
    const char * pin;      /* 物理ピン名（"P509" 等） */
    bind_func_t  func;
} binding_t;

/* RA8D ボード能力（hardware-confirmation の事実のみ。
 * ICU／GTIOC の可否が未確認のピンは「未確認」として保持し、
 * 検証器は合格にせず警告にする。U-T4 等の確定で更新する） */
typedef struct {
    const char * pin;
    int routed;        /* コネクタへ配線されている */
    int icu;           /* 1=可、0=不可、-1=未確認 */
    int gtioc;         /* 1=可、0=不可、-1=未確認 */
} pin_cap_t;

uint32_t sv_check_bindings(const binding_t * binds, uint32_t n_binds,
                           const pin_cap_t * board, uint32_t n_board,
                           uint32_t data_width, uint32_t addr_width,
                           vf_t * out, uint32_t out_cap,
                           sv_summary_t * summary);

/* AP-RA8D-0A の能力表（確認済み範囲）と標準バインディング */
uint32_t sv_board_ra8d(pin_cap_t * out, uint32_t cap);
uint32_t sv_binding_ssr_bus16(binding_t * out, uint32_t cap);

#endif /* SEQ_VALIDATE_H */
