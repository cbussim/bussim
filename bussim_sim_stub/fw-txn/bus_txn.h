/*
 * bus_txn.h - 要求・応答トランザクション層
 *
 * 論理的な受信語列をメッセージに組み立て、パケット定義に
 * 従って解釈し、要求・応答対応表で応答を選択して
 * エンジンの動的提示キューへ投入する。
 * 注意：入力は論理層の境界である。物理的な書込みサイクル
 * （HW-10、資料未入手）への接続は未確定であり、本層は
 * その手順を前提しない（transfer-direction-collation
 * v1.0 §5 参照）。
 *
 * データ駆動（P-51）：種別の切り出し方、組立語数、対応表、
 * 応答パケットはすべてパラメータと表であり、会社固有の
 * パケット構造はコードに埋め込まない。設計は
 * writepath-txn-design-v1.0-2026-11-14.md。
 */
#ifndef BUS_TXN_H
#define BUS_TXN_H

#include "../fw-engine/engine.h"

#define BUS_TXN_MAX_RULES    16
#define BUS_TXN_MAX_PACKETS  16
#define BUS_TXN_MAX_PKT_WORDS 32
#define BUS_TXN_LOG_MAX      128
/* 応答領域の ID。RA8D バックエンドは領域 ID を 0..7 の
 * 添字として扱うため、最上位の 7 を応答用に予約する。
 * シナリオ側が領域 7 を使う表では応答機能は無効になる
 * （統合側が検出して記録する） */
#define BUS_TXN_RESP_REGION  7u
#define BUS_TXN_RESP_SLOTS   4
#define BUS_TXN_FIFO_DEPTH   256   /* 受信FIFO（語単位） */
#define BUS_TXN_MAX_PENDING  8     /* 保留できる要求・応答の組
    （エンジンの動的提示キュー深度と同数。実装上の上限であり
    仕様値ではない） */

/* 要求・応答の組の読み出し専用ビュー */
typedef struct {
    uint8_t  kind;          /* 要求の種別 */
    uint16_t req_serial;    /* 要求の通し番号 */
    uint8_t  response_id;   /* 選択した応答パケット */
    uint32_t resp_ev_id;    /* 応答提示の実行記録ID */
} bus_txn_pending_t;

typedef struct {
    uint8_t  kind;          /* 種別コード */
    uint16_t cmd_mask;      /* 副指令（D1）の照合マスク */
    uint16_t cmd_value;     /* 副指令の期待値 */
    uint8_t  response_id;   /* 応答パケット ID（0 = 応答なし） */
    uint32_t delay_counts;  /* 要求確定から応答提示までの遅延 */
    uint8_t  enabled;
} bus_txn_rule_t;

typedef enum {
    TXN_LOG_RX = 1,       /* トランザクション受信 */
    TXN_LOG_MATCH,        /* 対応表に一致 */
    TXN_LOG_RESP,         /* 応答を投入した */
    TXN_LOG_NOMATCH,      /* 一致なし（記録のみ） */
    TXN_LOG_OVERFLOW,     /* 組立またはログの溢れ */
    TXN_LOG_DROPPED,      /* 応答スロット／キュー不足で落とした */
    TXN_LOG_LOSS,         /* 語欠落を検出した（組立を無効化） */
    TXN_LOG_RESYNC_DISCARD, /* 再同期中に破棄したトランザクション */
    TXN_LOG_RESYNC_END    /* 再同期を終了した */
} bus_txn_log_kind_t;

typedef struct {
    uint8_t  kind;          /* bus_txn_log_kind_t */
    uint64_t at;            /* 論理時刻 */
    uint16_t a;             /* RX/MATCH: 種別、RESP: パケット ID */
    uint16_t b;             /* 通し番号または語数 */
} bus_txn_log_t;

typedef struct {
    uint32_t rx_total;        /* 組み立てた受信件数 */
    uint32_t matched;         /* 一致件数 */
    uint32_t responded;       /* 応答投入件数 */
    uint32_t no_match;        /* 不一致件数 */
    uint32_t assembly_dropped;/* 語あふれで捨てた語数 */
    uint32_t fifo_dropped;    /* 受信FIFO溢れで捨てた語数 */
    uint32_t loss_events;     /* 欠落エピソード数（生産者だけが書く） */
    uint32_t packets_discarded; /* 欠落で無効化した組立中パケット数 */
    uint32_t resync_discarded;  /* 再同期中に応答を抑止した件数 */
    uint32_t resp_dropped;    /* 応答を落とした件数 */
    uint32_t log_dropped;     /* ログ溢れで落とした件数 */
} bus_txn_stats_t;

typedef struct {
    /* パラメータ */
    uint32_t words_per_txn;   /* 既定 7（packet-definition） */
    uint32_t kind_format;     /* 0 = 案A（ニブル）、1 = 案B（バイト） */
    /* 受信FIFO：単一生産者・単一消費者のリング。
     * fifo_tail は生産者（割込み文脈）だけが、fifo_head は
     * 消費者（タスク文脈）だけが更新する。要素数える共有
     * カウンタは持たない。空 = head==tail、満杯は1要素を
     * 空けて判定する。fifo_kind: 0 = データ、1 = 欠落印 */
    uint16_t fifo_data[BUS_TXN_FIFO_DEPTH];
    uint16_t fifo_addr[BUS_TXN_FIFO_DEPTH];
    uint8_t  fifo_kind[BUS_TXN_FIFO_DEPTH];
    volatile uint32_t fifo_head;
    volatile uint32_t fifo_tail;
    uint8_t  loss_unmarked;   /* 生産者専用：欠落印が未投入 */
    uint8_t  in_resync;       /* 消費者専用：再同期中 */
    uint64_t last_word_at;    /* 消費者専用：最後に語を処理した時刻 */
    uint64_t resync_idle_counts; /* 再同期を終える無受信の長さ
        （poll の now と同じ単位。仮置きの安全側パラメータで、
        正式な境界仕様が確定したら置き換える） */
    /* 組立中 */
    uint16_t asm_words[BUS_TXN_MAX_PKT_WORDS];
    uint32_t asm_count;
    /* 表 */
    bus_txn_rule_t rules[BUS_TXN_MAX_RULES];
    uint32_t n_rules;
    uint16_t packets[BUS_TXN_MAX_PACKETS][BUS_TXN_MAX_PKT_WORDS];
    uint32_t packet_len[BUS_TXN_MAX_PACKETS];
    /* 要求・応答の組の管理：選択した時点で登録し、
     * 応答の実行記録を確認したら消す。対応関係は組の
     * 中でのみ保持され、バスの占有とは無関係 */
    struct {
        uint8_t  used;
        uint8_t  kind;
        uint16_t req_serial;
        uint8_t  response_id;
        uint32_t resp_ev_id;
    } pending[BUS_TXN_MAX_PENDING];
    uint32_t log_cursor;    /* エンジン記録の走査位置 */
    /* 応答の接続 */
    engine_t * engine;
    uint16_t * resp_words;    /* 応答領域の実体（スロット×最大語数） */
    uint32_t resp_slot_words; /* 1 スロットの語数 */
    uint32_t resp_next_slot;
    uint32_t resp_ev_seq;
    /* ログと統計 */
    bus_txn_log_t log[BUS_TXN_LOG_MAX];
    uint32_t log_head, log_count;
    bus_txn_stats_t stats;
} bus_txn_t;

void bus_txn_init(bus_txn_t * t);
void bus_txn_set_rules(bus_txn_t * t, const bus_txn_rule_t * rules,
                       uint32_t n);
int  bus_txn_define_packet(bus_txn_t * t, uint8_t id,
                           const uint16_t * words, uint32_t len);
/* 応答提示の接続：resp_words はスロット数×resp_slot_words の
 * 実体で、エンジン記述子とバックエンドの両方に
 * BUS_TXN_RESP_REGION として登録済みであること */
void bus_txn_attach_engine(bus_txn_t * t, engine_t * engine,
                           uint16_t * resp_words, uint32_t resp_slot_words);

/* 取り込み口（割込み文脈から呼ぶ）：受信FIFOへ1語積むだけ。
 * 組立・解釈・応答選択は行わない。戻り値：1 = 積めた、
 * 0 = FIFO溢れで捨てた（fifo_dropped に数える） */
int  bus_txn_push_word(bus_txn_t * t, uint16_t addr, uint16_t data);

/* 処理（タスク文脈から周期的に呼ぶ）：FIFO を drain し、
 * 組立・解釈・対応表検索・応答投入まで進める。
 * 処理した語数を返す */
uint32_t bus_txn_poll(bus_txn_t * t, uint64_t now);

/* 同期版（試験・単純な統合用）：push して即 poll する */
void bus_txn_write_word(bus_txn_t * t, uint16_t addr, uint16_t data,
                        uint64_t now);

int      bus_txn_in_resync(const bus_txn_t * t);
uint32_t bus_txn_pending_count(const bus_txn_t * t);
int      bus_txn_pending_at(const bus_txn_t * t, uint32_t idx,
                            bus_txn_pending_t * out);
uint32_t bus_txn_log_count(const bus_txn_t * t);
const bus_txn_log_t * bus_txn_log(const bus_txn_t * t, uint32_t idx);
void bus_txn_stats(const bus_txn_t * t, bus_txn_stats_t * out);

#endif /* BUS_TXN_H */
