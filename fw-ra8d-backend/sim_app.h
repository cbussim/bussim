/*
 * sim_app.h -- FreeRTOS 統合層（RA8D模擬装置のアプリ側）
 *
 * 役割分担：
 *   ネットワーク系スレッド（ether サンプルの net_thread を置換した
 *   プロトコル処理）が、受信フレームに応じて領域ロード・イベント表
 *   構築・開始/停止を行う。本ファイルは「エンジン実行タスク」と
 *   「記録送信タスク」と初期化を提供し、プロトコル解釈は持たない。
 *
 * 記録の出口は sim_record_sink()（弱い既定実装あり）。
 * プロトコル層が EVENT フレーム化して PC へ送る。
 */
#ifndef SIM_APP_H
#define SIM_APP_H

#include "engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* エンジンとバックエンドを生成し、タスクを静的確保で起動する。
 * engine_storage は呼び出し側が静的に用意する（約330 KB）。 */
int sim_app_init(void *engine_storage, size_t engine_storage_size,
                 const seq_desc_t *seqs, uint32_t n_seqs,
                 const barrier_desc_t *barriers, uint32_t n_barriers,
                 const region_desc_t *regions, uint32_t n_regions);

/* 実行開始・停止（プロトコル層から呼ぶ） */
int  sim_app_start(uint64_t start_time);
/* STOP 処理には2つの時点がある（監査 P-2 の修正）：
 *   受付時点 … 本関数の入口で停止ゲートが立ち、以後の
 *              engine_step 開始が禁止される。
 *   完了時点 … 本関数から戻る時点。実行中だった engine_step
 *              の完了を待ち、engine_stop まで済んでいるため、
 *              実行記録の件数と内容は確定しており、EXECLOG
 *              を生成してよい。
 * 完了待ちの間、本関数は s_engine_lock を保持しない
 * （busy の観測の瞬間だけ取得する。engine_task の step
 * 進行と record_task の記録読出しを妨げないため） */
void sim_app_stop(void);

/* エンジンロックの取得／解放（EXECLOG 送出側用）。
 * 送出側が記録の正本を読む区間を、記録読出し（record_task）・
 * 停止（engine_stop）・再生成（load_table）と直列化する。
 * ただし本ロックだけでは実行中の engine_step の追記は止まら
 * ない。STOP 後の確定は sim_app_stop のゲート＋完了待ちが
 * 担い、本 API は送出区間の直列化を担う（役割分担は
 * bussim-connection-audit C-4 と P-2 修正報告を参照） */
void sim_app_engine_lock(void);
void sim_app_engine_unlock(void);

/* 確定した表の参照渡し（段階5接続仕様）。
 * 記述子を統合層側の静的配列へ写し、エンジンを同じ
 * ストレージ上に作り直して検証する。イベント配列そのもの
 * はコピーしない（呼び出し側のバッファを参照する）。
 * 実行中は -3 を返し、現在の実行には一切触れない。
 * バリアは init 時のものを維持する（段階5の範囲）。 */
int  sim_app_load_table(const seq_desc_t *descs, uint32_t n_descs,
                        const region_desc_t *regions, uint32_t n_regions);

/* 3 段階記録の設定（次回 create_engine から効く）。
 * SIM_APP_LOG_TIER3_OFF で従来方式（全件記録）に戻す。 */
#define SIM_APP_LOG_TIER3_OFF 0xFFFFFFFFu
void sim_app_set_log_tier3(uint32_t abnormal_cap);

/* 実行中かどうか */
int  sim_app_is_running(void);

/* 統合層のエンジン（記録送出用。所有権は統合層が保持する） */
engine_t *sim_app_engine(void);

/* 要求・応答トランザクション層（統合層が所有する）。
 * 表に BUS_TXN_RESP_REGION が含まれると load_table が
 * 自動で接続する。書込みストローブ側は WR 割込み
 * （PA10＝IRQ4）から sim_app_write_word を呼ぶ形で接続した
 * （本ベンチの手順はインターフェース仕様書 §4.4.2。
 * 既設 FPGA のサイクル HW-10 は資料未入手のまま） */
#include "../fw-txn/bus_txn.h"
bus_txn_t * sim_app_txn(void);
void sim_app_write_word(uint16_t addr, uint16_t data);

/* START 受理時刻の記録と、実行開始までの遅延の取得。
 * プロトコル層が受理時に sim_app_note_accept(受理時刻) を
 * 呼び、sim_app_start が開始時点との差を記録する。
 * 単位はバックエンドの論理カウント。未記録なら -1 */
void     sim_app_note_accept(uint64_t accepted_at);
int64_t  sim_app_start_delay(void);

/* 実行記録の出口。1件ごとに呼ばれる（記録タスク文脈）。
 * 既定実装は何もしない。プロトコル層が強い定義で差し替える。 */
void sim_record_sink(const exec_log_t *rec);

#ifdef __cplusplus
}
#endif

#endif /* SIM_APP_H */
