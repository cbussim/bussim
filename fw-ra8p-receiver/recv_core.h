/*
 * recv_core.h -- 対抗側（RA8P）検証コア：ハード非依存部
 *
 * バスから読んだ語列を7語メッセージに組み立て、packet-definition.md
 * （仮定義 v0.1）に従って種別判別と通し番号の連続性検査を行い、
 * 結果を集計する。ヘルスチェックの遅延統計もここで持つ。
 *
 * このファイル（と recv_core.c）は FSP／FreeRTOS に依存しない素のC。
 * ホストの gcc -fsyntax-only で確認済み。ボード依存は board_ra8p.h、
 * スレッド構成は bus_master_ra8p.c を参照。
 *
 * 検証規則（packet-definition.md「受信側の検証」）：
 *   - 種別ごとに12ビット通し番号の連続性を見て欠落を数える
 *   - D1／D2の送信カウンタ（全種別共通）でも全体の抜けと順序を確認する
 *   - 組立器は D0 の種別が既知でない語を捨てて再同期する（受信開始位置が
 *     メッセージ途中でも自動で合うようにするため）
 */
#ifndef RECV_CORE_H
#define RECV_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "busmock_params.h" /* 共有パラメータ定義（バスモック共通ヘッダ） */

/* 検証フラグ（rx_core_init の vflags） */
#define RX_VFLAG_COUNTER_CHECK   (1u << 0) /* D1/D2送信カウンタの連続性も見る */
#define RX_VFLAG_TEMPLATE_STREAM (1u << 1) /* テンプレート方式の列：
    通し番号・カウンタはブロック局所値のため連続性では判定せず、
    件数と語パターンの整合（D3..D6 = tx+1..+4）で照合する */

/* 種別スロット（集計の並び） */
#define RX_KIND_SLOT_REPLY     0u
#define RX_KIND_SLOT_SWEEP     1u
#define RX_KIND_SLOT_DISPLAY   2u
#define RX_KIND_SLOT_ALARM     3u
#define RX_KIND_SLOTS          4u

/* 種別ごとの集計 */
typedef struct
{
    uint8_t  code;       /* このスロットの種別コード（0＝未設定、その種別は扱わない） */
    uint32_t received;   /* 受信したメッセージ数 */
    uint32_t lost;       /* 通し番号の前方ギャップから推定した欠落数 */
    uint32_t dup_ooo;    /* 重複・逆行（古い番号の再着）の数 */
    bool     synced;     /* 初回の通し番号を取り込んだか */
    uint16_t last_seq;   /* 最後に受理した通し番号 */
} rx_kind_stats_t;

/* 集計一式（報告の入力。env系はグルーが報告直前に差し込む） */
typedef struct
{
    uint64_t total_msgs;                    /* 組立が完了したメッセージ総数 */
    rx_kind_stats_t kind[RX_KIND_SLOTS];
    uint32_t resync_drops;                  /* 組立器が再同期で捨てた語数 */
    uint32_t pattern_errors;                /* 語パターン不整合（テンプレート方式時） */
    /* D1/D2 送信カウンタの照合 */
    bool     ctr_synced;
    uint64_t ctr_lost;                      /* カウンタの前方ギャップ推定欠落数 */
    uint32_t ctr_dup_ooo;                   /* カウンタの重複・逆行数 */
    /* ヘルスチェック統計（P-08/P-09） */
    uint32_t hc_requests;                   /* 発行数 */
    uint32_t hc_responses;                  /* 期限内外を問わず応答が返った数 */
    uint32_t hc_timeouts;                   /* 応答が返らなかった数 */
    uint32_t hc_over_deadline;              /* 期限（既定100 µs）超過数（タイムアウト含む） */
    uint32_t hc_last_us;                    /* 直近の応答遅延 [µs] */
    uint32_t hc_max_us;                     /* 最大応答遅延 [µs] */
    uint64_t hc_sum_us;                     /* 平均算出用の合計 [µs] */
    /* 最初の異常（報告用に1件だけ保持） */
    bool     has_first_error;
    char     first_error[96];
    /* 環境カウンタ（グルーが報告前に差し込む） */
    uint64_t words_read;                    /* バスから読んだ総語数 */
    uint32_t sector_count;                  /* IRQ0セクタ通知の受信数 */
    uint32_t reply_irq_count;               /* IRQ2の受信数（参考） */
} rx_stats_t;

/* コア状態 */
typedef struct
{
    busmock_params_t params;                /* 検証に使うパラメータの写し */
    uint32_t         vflags;
    uint16_t         win[BUSMOCK_MSG_WORDS]; /* 組立中の窓 */
    uint8_t          win_len;
    uint32_t         ctr_expected;          /* 次に期待する送信カウンタ値 */
    rx_stats_t       st;
} rx_core_t;

/* 初期化。params の写しを保持する（後から差し替える場合は set_params）。 */
void rx_core_init(rx_core_t * core, const busmock_params_t * params, uint32_t vflags);

/* パラメータ写しの差し替え（種別コード・KIND_FORMAT・HDR_WORDSの変更に追随）。 */
void rx_core_set_params(rx_core_t * core, const busmock_params_t * params);

/* 語を1つ組立器へ入れる。7語そろって種別が妥当なら true を返し、
 * msg_out にメッセージ（ヘッダ部込みの7語）を返す。 */
bool rx_asm_feed_word(rx_core_t * core, uint16_t word, uint16_t msg_out[BUSMOCK_MSG_WORDS]);

/* 組立済みメッセージ1件を照合し、集計へ反映する。 */
void rx_verify_message(rx_core_t * core, const uint16_t msg[BUSMOCK_MSG_WORDS]);

/* ヘルスチェック1回の結果を記録する。
 * responded=false（タイムアウト）は期限超過としても数える。 */
void rx_hc_record(rx_core_t * core, bool responded, uint32_t latency_us, uint32_t deadline_us);

/* 集計のスナップショットを取る（env系フィールドは呼び手が上書きする）。 */
void rx_stats_snapshot(const rx_core_t * core, rx_stats_t * out);

/* 集計を人間可読テキスト（UDP報告用）に整形する。戻り値は書き込みバイト数。 */
int rx_format_report(const rx_stats_t * st, char * buf, size_t buf_len);

#endif /* RECV_CORE_H */
