/*
 * busmock_core.h - バスシミュレータ送信側コア（ハード非依存）
 *
 * 目的：既設MPUの処理上限を実測するシミュレーター（RA8D＝FPGA役）の
 * ロジック部。PC間プロトコル（protocol.md v0.3）のフレーム処理、
 * パラメータ保持（parameters.md P-25／P-26）、蓄積バッファ管理、
 * バス供給の進行管理（ペーシング・停止条件）、統計の集計を担う。
 *
 * ハード依存（GPIO提示、RD監視、GPT、割込み、UDP送受信）は
 * busmock_board.h の向こう側に隔離し、本コアは素のCだけで書く。
 * 呼び出し規約：
 *   - busmock_core_note_hc_request() のみ割込み文脈から呼んでよい
 *     （volatileカウンタの加算だけを行う）。
 *   - それ以外はすべてスレッド文脈（netスレッド／供給スレッド）から。
 *     送信コールバック（busmock_tx_fn_t）もその文脈でのみ呼ばれる。
 *   - 供給スレッドと net スレッドが同時に触る状態は、供給側が
 *     g_word_pos 等の単一ワード変数を読み書きする範囲に限る。
 */
#ifndef BUSMOCK_CORE_H
#define BUSMOCK_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include "busmock_params.h"

/* 状態（protocol.md v0.3 の状態値） */
#define BUSMOCK_STATE_IDLE    0u /* 待機 */
#define BUSMOCK_STATE_LOADING 1u /* 受信中 */
#define BUSMOCK_STATE_READY   2u /* 供給可能 */
#define BUSMOCK_STATE_SERVING 3u /* 供給中 */
#define BUSMOCK_STATE_ERROR   4u /* エラー */

/* フレーム種別（protocol.md v0.3） */
#define BUSMOCK_FT_HELLO         0x01u
#define BUSMOCK_FT_LOAD_BEGIN    0x10u
#define BUSMOCK_FT_LOAD_DATA     0x11u
#define BUSMOCK_FT_LOAD_END      0x12u
#define BUSMOCK_FT_SET_PARAM_ALL 0x18u
#define BUSMOCK_FT_SET_PARAM_ONE 0x19u
#define BUSMOCK_FT_GET_PARAM_ALL 0x1Au
#define BUSMOCK_FT_START         0x20u
#define BUSMOCK_FT_STOP          0x21u
#define BUSMOCK_FT_STATUS_REQ    0x30u
#define BUSMOCK_FT_STATUS        0x31u
#define BUSMOCK_FT_LOG           0x32u
#define BUSMOCK_FT_PARAM_ALL     0x33u

#define BUSMOCK_FRAME_MAX_PAYLOAD 4096u /* protocol.md: 長さ最大 4096 */

/* STATUS（v0.3）のペイロード長：状態1＋u32×7＋モード1＝30バイト */
#define BUSMOCK_STATUS_PAYLOAD_LEN 30u

/* 送信コールバック（ボード層の transport_write を渡す） */
typedef void (* busmock_tx_fn_t)(const uint8_t * p_data, uint32_t length);

/* 統計（STATUS で報告する分＋α）。割込みから触るのは hc_* のみ */
typedef struct
{
    volatile uint32_t stored_msgs;  /* 蓄積メッセージ数 */
    volatile uint32_t served_msgs;  /* 供給済メッセージ数 */
    volatile uint32_t bus_reads;    /* バス読取回数（語単位） */
    volatile uint32_t errors;       /* エラー数（CRC不一致・アンダーラン等） */
    volatile uint32_t hc_requests;  /* ヘルスチェック要求数（ISRが加算） */
    volatile uint32_t hc_late;      /* ヘルスチェック期限超過数（ISRが加算） */
    volatile uint32_t sector_sent;  /* セクタ通知送信数 */
    volatile uint32_t scans_done;   /* 完了スキャン数（停止条件3用） */
} busmock_stats_t;

/* 初期化。buf は蓄積バッファ（ボード層が SDRAM 等に確保した領域）、
 * buf_words はその語数。tx_fn はフレーム送信に使う。 */
void busmock_core_init(uint16_t * buf, uint32_t buf_words, busmock_tx_fn_t tx_fn);

/* 受信バイト列を流し込む（ストリームとして解釈し、フレームが揃えば処理）。
 * now_ms は単調増加のミリ秒（停止条件2・ペーシングの基準）。 */
void busmock_core_rx_bytes(const uint8_t * p_data, uint32_t length, uint32_t now_ms);

/* 周期処理：ペーシング補充と停止条件（経過時間）の判定。netスレッドから
 * 10 ms 程度の周期で呼ぶ。 */
void busmock_core_poll(uint32_t now_ms);

/* セクタ通知1回分を数える。GPT割込みからは直接呼ばず、ボード層が
 * 溜めたティックを net スレッド文脈でまとめて呼ぶ。 */
void busmock_core_on_sector_tick(void);

uint8_t busmock_core_state(void);
bool    busmock_core_serving(void);
const busmock_params_t * busmock_core_params(void);
const busmock_stats_t * busmock_core_stats(void);

/* ---- バス供給（供給スレッドから） ---- */

/* 次メッセージを出してよいか（IRQ2＝リプライ割込を立てる条件）。
 * 供給中かつ蓄積があり、ペーシング（レート上限）が許す場合に真。
 * メッセージの途中（2語目以降）は常に真（出し始めたものは出し切る）。 */
bool busmock_core_word_available(void);

/* 現在提示すべき語。蓄積が無い場合は 0 を返す（提示自体は呼び手の仕事）。
 * この関数は状態を進めない。供給は「先行提示」方式：現ポインタの語を
 * 常時駆動し、読了（RD立ち上がり）で次へ進める。 */
uint16_t busmock_core_current_word(void);

/* 1語の読み取り完了（アドレス一致のRD立ち上がり）で呼ぶ。
 * ポインタ前進、メッセージ境界での served 加算、停止条件判定を行う。
 * 蓄積列の末尾では先頭へ回る（環状供給）。フラッド測定では有限長の
 * 列を繰り返し流すのが前提で、served_msgs は回っても数え続ける。 */
void busmock_core_on_word_read(uint32_t now_ms);

/* ---- ヘルスチェック（割込み文脈から呼んでよい） ---- */
/* 要求1件を数える。late は期限（P-09: 100 µs）超過の判定結果。
 * 期限判定そのものはボード層（エッジのハードウェア時刻が必要）。 */
void busmock_core_note_hc_request(bool late);

/* LOG フレーム（0x32）で文字列を PC へ送る（画面ログ欄用）。 */
void busmock_core_send_log(const char * p_text);

#endif /* BUSMOCK_CORE_H */
