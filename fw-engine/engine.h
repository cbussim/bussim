/*
 * engine.h -- 汎用バス通信シミュレータ 実行エンジン（ハードウェア非依存）
 *
 * simulator-architecture.md の §2（共通イベント形式）・§3（実行エンジンと
 * 調停）・§4.4（同期の安全規則）・§4.5（実行予算）・§3.4（バッファ
 * 整合性）を実装する最小形。GPIOやFSPには一切依存せず、バス側の実処理は
 * backend_t の関数テーブル越しに行う。ホストでは模擬バックエンド、
 * RA8Dでは実バスバックエンドを接続する。
 *
 * 時刻は全て64ビット論理時刻（§2.4）。32ビットカウンタの折り返し
 * 拡張はバックエンドの責務であり、エンジンは now64() だけを見る。
 */
#ifndef SIM_ENGINE_H
#define SIM_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define ENGINE_MAX_SEQ      8
#define ENGINE_MAX_BARRIER  8
#define ENGINE_MAX_REGION   8
#define ENGINE_RESP_QUEUE   8   /* 動的提示（要求応答）の投入深度 */
#define ENGINE_LOG_MAX      8192
#define ENGINE_DEFAULT_PROGRESS_WINDOW 1024u
#define ENGINE_DEFAULT_STEP_BUDGET     4096u

/* 時刻指定方式 */
enum {
    TK_ABS  = 0, /* 絶対（開始起点の論理時刻） */
    TK_REL  = 1, /* 直前イベント完了からの相対 */
    TK_NONE = 2  /* 時刻なし（到達次第） */
};

/* 動作種別（architecture §2.2） */
enum {
    EV_PRESENT = 1, /* 列データ区間を供給可能にする */
    EV_IRQ_SET,     /* 出力線を指定値にする（aux: 線番号 | 値<<8） */
    EV_WAIT_TIME,   /* time カウントだけ待つ */
    EV_WAIT_SERVED, /* cond_val 語の追加供給を待つ（相対） */
    EV_WAIT_SYNC,   /* バリア到着（aux: バリアID） */
    EV_BRANCH,      /* 条件で cond_val（イベント位置）へ分岐 */
    EV_LOOP,        /* aux 回だけ cond_val（イベント位置）へ戻る */
    EV_MARK,        /* 実行記録に印を残す */
    EV_END          /* シーケンス終了 */
};

/* BRANCH の条件種別 */
enum {
    COND_ALWAYS   = 0,
    COND_SERVED_GE = 1, /* 累積供給数 >= cond_val */
    COND_TIME_GE   = 2  /* 現在論理時刻 >= cond_val */
};

/* 時刻の出所（architecture §2.3） */
enum {
    PROV_MEASURED = 0, PROV_CONFIG = 1, PROV_ESTIMATED = 2, PROV_GENERATED = 3
};

/* 実行結果コード（architecture §7 の異常区別） */
enum {
    RES_OK = 0,
    RES_CONTENTION,     /* 調停で直列化され遅れた */
    RES_SYNC_TIMEOUT,   /* バリアのタイムアウト */
    RES_SYNC_ERROR,     /* バリア破綻（参加者消失・STOP等）で解放 */
    RES_SYNC_DEADLOCK,  /* 循環待ち検出で破綻 */
    RES_BUDGET,         /* 実行予算超過（回数／時間進行） */
    RES_DATA_STALE,     /* 世代不一致（古い参照） */
    RES_DATA_UNDERRUN,  /* 逐次転送の未到着を待った */
    RES_RANGE,          /* 参照範囲異常 */
    RES_LATE            /* 期限超過（予定より遅れて実行された） */
};

/* イベント属性（ev_t.flags）。供給側が正本であり、エンジンと
 * 記録側はこの属性に従う（窓判定を各所で独自計算しない）。 */
#define EV_FLAG_PEAK_WINDOW (1u << 0)  /* 小セクタ窓内のイベント */
#define EV_FLAG_DESIGNATED  (1u << 1)  /* テンプレートの指定機（差し替え対象） */

/* イベント（architecture §2.1、32バイトレコードの論理形） */
typedef struct
{
    uint32_t ev_id;
    uint8_t  time_kind;   /* TK_* */
    uint8_t  action;      /* EV_* */
    uint8_t  cond;        /* COND_*（BRANCH用） */
    uint8_t  prov;        /* PROV_* */
    uint64_t time;        /* ABS: 絶対論理時刻 / REL: 相対カウント / WAIT_TIME: 待機カウント */
    uint16_t region;      /* PRESENT: 領域ID */
    uint32_t offset;      /* PRESENT: 領域内オフセット（語） */
    uint32_t length;      /* PRESENT: 語数 */
    uint32_t generation;  /* PRESENT: 期待する世代番号 */
    uint32_t target;      /* BRANCH/LOOP: 分岐先のイベント位置 */
    uint32_t flags;       /* EV_FLAG_*（供給側が設定する属性） */
    uint64_t cond_val;    /* WAIT_SERVED: 語数 / BRANCH条件 COND_*: 閾値 */
    uint32_t aux;         /* IRQ_SET: 線|値<<8 / WAIT_SYNC: バリアID / LOOP: 繰返し回数 */
    uint32_t src_ref;     /* 元データの識別情報 */
} ev_t;

/* イベント供給元（No.14 共通インターフェース）。
 * 実行エンジンはシーケンスごとに供給元から次イベントを取得する。
 * 供給元の実装：テーブル（seq_desc_t の events 配列。source == NULL の
 * 従来方式）、テンプレート繰り返し（provider_template）、将来の
 * 窓ストリーム。供給元固有の処理はエンジンへ持ち込まない。
 *
 * next() の意味論：
 *  - EVSRC_READY：ev に次のイベントが入った。ev は次の next()
 *    呼び出しまで有効な借用で、エンジンはその場で消費する。
 *    時刻は絶対時刻で、非減少順に返すこと。PRESENT の参照する
 *    語範囲は、返却時点で実機に載っていることを供給元が保証する。
 *  - EVSRC_WAIT：供給待ち（未到着）。エンジンは他列を進め、
 *    マスタークロックは止めない。
 *  - EVSRC_END：この供給元の列は終端。
 *  - EVSRC_ERROR：欠落・順序異常など。run は無効として扱う。
 * reset() は run 開始時に呼ばれる。
 * BRANCH/LOOP（位置参照）を使う列はテーブル供給に限定する。 */
typedef enum {
    EVSRC_READY = 0,
    EVSRC_WAIT,
    EVSRC_END,
    EVSRC_ERROR
} evsrc_status_t;

typedef struct
{
    evsrc_status_t (*next)(void *ctx, ev_t *ev);
    void           (*reset)(void *ctx);
    void *ctx;
} event_source_t;

/* シーケンス記述子。調停優先度はタスク優先度とは独立（architecture §3.2） */
typedef struct
{
    uint8_t        seq_id;
    uint8_t        arb_prio;      /* 大きい方が調停で優先 */
    const ev_t    *events;        /* テーブル供給の配列（source != NULL なら不使用） */
    uint32_t       n_events;      /* テーブル供給の件数／供給元方式では総件数の目安 */
    uint64_t       budget_max_events; /* 0 = 既定（無制限でなくエンジン既定値） */
    uint32_t       progress_window;   /* 0 = 既定 1024 */
    const event_source_t *source; /* NULL = テーブル供給（従来方式） */
} seq_desc_t;

/* バリア定義（architecture §4.4）。timeout は最初の到着からの論理カウント */
typedef struct
{
    uint32_t id;
    uint8_t  participants[ENGINE_MAX_SEQ];
    uint32_t n_participants;
    uint64_t timeout;
    bool     allow_infinite; /* true のときだけ timeout=0（無制限）を許可 */
} barrier_desc_t;

/* データ領域（architecture §3.4） */
typedef struct
{
    uint16_t id;
    uint32_t capacity_words;
    uint32_t loaded_words;   /* 逐次転送の高水位 */
    uint32_t generation;
    int      owner_seq;      /* -1 = 共有 */
} region_desc_t;

/* バスバックエンド（ホスト模擬／RA8D実機で実装を差し替える） */
typedef struct
{
    uint64_t (*now64)(void *ctx);        /* 64ビット論理時刻（単調） */
    /* 事前提示（アーミング、任意）：予定時刻 at の PRESENT を前もって
     * 準備する。0 = 準備できた。非0（範囲が未到着など）ならエンジンは
     * 次の step で再試行する。信号の実変化は present（確定）から。 */
    int (*present_arm)(void *ctx, uint16_t region, uint32_t offset, uint32_t length, uint64_t at);
    void (*present)(void *ctx, uint16_t region, uint32_t offset, uint32_t length);
    void (*present_clear)(void *ctx);
    uint64_t (*served_total)(void *ctx); /* 累積で相手に読まれた語数 */
    /* 現在の提示が実際に始まった時点（先頭語を駆動した時点）の
     * 累積読取数。提示完了判定の基準はこちらを使う。アーミング
     * 時点の累積で基準を取ると、自律開始した提示で開始前に読ま
     * れた前提示の残り語が次の提示の消化に数えられ、提示が途中
     * で打ち切られて語が失われる（2026-12-02 特定の欠陥）。
     * NULL のバックエンドでは従来の基準にフォールバックする */
    uint64_t (*present_base)(void *ctx);
    /* 現在の提示が実際に始まった論理時刻（先頭語を出した時刻）。
     * タイマ自律開始の提示では、エンジンの確定処理（step）が予定
     * より遅れても信号自体は予定どおり始まっている。実行記録の
     * executed は信号の開始時刻でなければならないため、バック
     * エンドが実開始時刻を持つ場合はそちらを採る。0 = まだ始まっ
     * ていない（使用権競合で遅延した開始など。その場合は確定側
     * の時刻を使う）。NULL のバックエンドでは従来どおり step の
     * 時刻を使う（2026-12-08 追加） */
    uint64_t (*present_started_at)(void *ctx);
    void (*irq_set)(void *ctx, int line, int value);
    void *ctx;
} backend_t;

/* 実行記録（architecture §7） */
typedef struct
{
    uint32_t ev_id;
    uint8_t  seq_id;
    uint8_t  action;
    uint8_t  result;      /* RES_* */
    uint64_t scheduled;   /* 予定（論理時刻） */
    uint64_t executed;    /* 実行（論理時刻） */
    int64_t  delay;       /* executed - scheduled */
    uint32_t src_ref;
    uint8_t  prov;
    uint8_t  flags;       /* LOG_FLAG_* */
} exec_log_t;

#define LOG_FLAG_PEAK_WINDOW (1u << 0)  /* 小セクタ窓内（EV_FLAG_PEAK_WINDOW 由来） */

/* 実行記録の集計（3 段階記録の第 3 段階）。
 * 詳細に残らなかった分も含め、全実行イベントについての集計。
 * 異常＝ result != RES_OK。max_delay は異常分についての最大。 */
typedef struct
{
    uint32_t total;                 /* 実行総数 */
    uint32_t per_result[10];        /* RES_* 別件数 */
    uint32_t abnormal_total;        /* 異常総数 */
    uint32_t abnormal_per_result[10];
    int64_t  max_delay;             /* 異常分の最大遅延 */
    uint32_t max_delay_ev_id;
    uint64_t max_delay_time;
    uint64_t first_abnormal_time;   /* 最初の異常の実行時刻 */
    uint64_t last_abnormal_time;    /* 最後の異常の実行時刻 */
    uint32_t abnormal_detail_recorded;  /* 詳細に残した異常（ピーク外） */
    uint32_t abnormal_detail_in_peak;   /* 詳細に残した異常（ピーク内） */
    uint32_t abnormal_detail_dropped;   /* 詳細に残せなかった異常 */
    uint32_t peak_detail_recorded;      /* 詳細に残したピーク区間分 */
    bool     detail_overflow;       /* 詳細枠の超過があった */
} engine_log_summary_t;

typedef struct engine_s engine_t;

/* 生成・初期化。記述子はエンジン存続中は有効であること。 */
engine_t *engine_create(const backend_t *backend,
                        const seq_desc_t *seqs, uint32_t n_seqs,
                        const barrier_desc_t *barriers, uint32_t n_barriers,
                        const region_desc_t *regions, uint32_t n_regions);

/* 静的確保版（実機用）：呼び出し側が用意したストレージに生成する。
 * 必要サイズは engine_storage_size()。malloc を使わない。 */
/* 時刻まわりの設定：late_tol = 期限超過と記録する遅延の許容
 * （0 = 遅延があれば記録）。arm_lead = PRESENT を事前提示する
 * 先行幅（0 = アーミング無効）。 */
void engine_set_timing(engine_t *e, uint64_t late_tol, uint64_t arm_lead);

size_t engine_storage_size(void);

/* 静的確保用ストレージの固定サイズ（ターゲット＝ARM EABI での
 * sizeof(engine_t) と一致する値）。概数（例：340 KiB）で確保
 * せず実所要と一致させるために使う。ホスト ABI ではポインタ
 * 幅の差で sizeof(engine_t) が異なる（x86-64 実測 329,968 B）
 * ため、ホストでは engine_storage_size() を使うこと。
 * ターゲットビルドでは engine.c が一致を静的に検証する
 * （engine_t の構成を変えたら本値も追随させること）。 */
/* 2026-11-27：event_source_t 導入で seq_rt_t に供給元用の現イベント
 * 保持（ev_t＋状態）を追加し、1 列あたり +64 B × 8 列 = +512 B。
 * ホスト実測も +512 B（329,968 → 330,480）で一致。ターゲット値は
 * 従来値 329,944 に同じ +512 を加えたもの。e² studio の実ビルドで
 * _Static_assert が最終確認する。
 * 同日：3 段階記録の集計（engine_log_summary_t＋設定 8 B）で
 * +160 B（ホスト実測 330,480 → 330,640）。同じ差分を加算。
 * 2026-12-08：backend_t に present_started_at（関数ポインタ
 * 1 本）を追加し +8 B（ホスト実測 330,712 → 330,720）。
 * 同じ差分を加算。 */
#define ENGINE_STORAGE_SIZE  330688U

engine_t *engine_create_static(void *storage, size_t storage_size,
                               const backend_t *backend,
                               const seq_desc_t *seqs, uint32_t n_seqs,
                               const barrier_desc_t *barriers, uint32_t n_barriers,
                               const region_desc_t *regions, uint32_t n_regions);

/* 動的提示の投入（要求・応答トランザクション層から使う）。
 * シーケンス表とは独立に、時刻 at に region の語列を提示する。
 * 調停は通常の提示と同じ規則で、完了まで実行記録に残る。
 * 戻り値：0 = 投入できた、-1 = キュー満杯、-2 = 領域が無い */
int engine_queue_present(engine_t *e, uint16_t region, uint32_t offset,
                         uint32_t length, uint64_t at, uint32_t ev_id);
uint32_t engine_resp_pending(const engine_t *e);

/* ロード時検証：PRESENT範囲、世代の初期整合、分岐/ループ目標、
 * バリア参加者の実在、タイムアウト必須。問題数を返し、
 * 詳細は engine_last_errors() で取得する。 */
uint32_t engine_validate(engine_t *e);
const char *engine_last_errors(engine_t *e);

/* 開始前チェック：全PRESENTの世代が現在の領域世代と一致するか。 */
bool engine_start_check(engine_t *e);

/* 実行。start_time は開始の論理時刻（通常は backend.now64()）。 */
void engine_start(engine_t *e, uint64_t start_time);
void engine_step(engine_t *e);          /* スケジューリングを1回回す */
void engine_stop(engine_t *e);          /* 全バリア破綻・全シーケンス解放 */

/* 逐次転送側のAPI（architecture §3.4） */
bool engine_region_write(engine_t *e, uint16_t region, uint32_t offset, uint32_t length);
bool engine_region_extend_load(engine_t *e, uint16_t region, uint32_t loaded_words);
bool engine_region_bump_generation(engine_t *e, uint16_t region);

/* 参照用 */
bool engine_all_done(engine_t *e);
int  engine_seq_state(engine_t *e, uint8_t seq_id); /* seq_state_t を返す。-1=無し */
uint32_t engine_log_count(engine_t *e);
const exec_log_t *engine_log(engine_t *e, uint32_t idx);
uint64_t engine_total_executed(engine_t *e);
bool engine_supply_error(engine_t *e); /* 供給元が EVSRC_ERROR を返したか */

/* 3 段階記録の有効化：ピーク区間（LOG_FLAG_PEAK_WINDOW）は全点詳細、
 * ピーク外の正常は集計のみ、ピーク外の異常は abnormal_cap 件まで
 * 詳細に残す。未設定時は従来通り全件記録する。
 * 上限は容量計算から呼び出し側が決める
 * （全体 − ピーク詳細の見込み − 予備）。 */
void engine_set_log_tier3(engine_t *e, uint32_t abnormal_cap);
void engine_log_summary(engine_t *e, engine_log_summary_t *out);


/* 診断・計測（GUI 非依存）。領域の使用状況と、実行記録から
 * 集計した統計を返す。実機・ホスト共通。 */
typedef struct
{
    uint32_t capacity_words;
    uint32_t loaded_words;
    uint32_t generation;
    bool     locked;        /* 提示中（書込みロック中）か */
} engine_region_status_t;

bool engine_region_status(engine_t *e, uint16_t region,
                          engine_region_status_t *out);

typedef struct
{
    uint64_t executed;      /* 実行したイベント総数 */
    uint32_t log_count;     /* 実行記録の件数 */
    bool     log_overflow;  /* 記録が容量を超えたか */
    uint32_t seqs_done;     /* 完了したシーケンス数 */
    uint32_t n_ok;
    uint32_t n_late;        /* 期限超過（RES_LATE） */
    uint32_t n_contention;  /* 調停遅延 */
    uint32_t n_timeouts;    /* バリアのタイムアウト */
    uint32_t n_errors;      /* 同期破綻・予算・範囲・陳腐化等 */
    uint32_t n_underrun;    /* 逐次転送の未到着待ち */
    int64_t  max_delay;     /* 最大の実行遅延（論理カウント） */
} engine_stats_t;

void engine_stats(engine_t *e, engine_stats_t *out);
#endif /* SIM_ENGINE_H */
