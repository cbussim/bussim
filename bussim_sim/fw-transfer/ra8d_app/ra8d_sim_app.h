/*
 * ra8d_sim_app.h - 装置側アプリケーション核（段階5）
 *
 * 役割：フレーム列の受付 → table_builder による検証・構築 →
 * START の受理 → 呼び出し側への開始通知 → 実行記録の送出。
 *
 * 媒体（ファイル／UDP／FSP イーサ）と実行バックエンド
 * （ホスト模擬／RA8D 実機）には依存しない。実機では
 * FSP 側グルー（ra8d_ether_glue.c）が受信バイト列を
 * app_feed へ渡し、開始通知を受けてエンジンを実時間で
 * 駆動し、完了後に app_emit_execlog で記録を送出する。
 * ホストでは app_run.c が同じ核を UDP で駆動する。
 *
 * 安全規律（既存の転送層と同一）：確定するまで実行せず、
 * 検証に失敗したら理由を保持して拒否する。部分的な表は
 * 決して実行側へ渡らない。
 *
 * セッション規律（2026-11-13 レビューで追加）：
 *  - 転送はセッション単位。最初の BEGIN を送った送信元
 *    （peer トークン）でセッションを固定し、EXECLOG の
 *    送出先もその peer とする
 *  - セッション中の別 peer からのフレームは、状態に
 *    一切触れずに拒否する（APP_EV_WRONG_PEER）
 *  - START 受理後は実行中として扱い、同一 peer からの
 *    追加フレームも状態を変えずに拒否する
 *    （APP_EV_BUSY）。現在の実行は継続する
 *  - 拒否が既存の実行状態を破棄することは決してない。
 *    セッションの終了は app_session_close（送出完了後）
 *    だけが行う
 *  - 未確定のまま放置された転送は app_expire_staging で
 *    破棄できる（受信タイムアウトの受け皿）。開始済みの
 *    セッションは失効させられない
 */
#ifndef RA8D_SIM_APP_H
#define RA8D_SIM_APP_H

#include "../table_builder.h"
#include "../seq_codec.h"

typedef enum {
    APP_EV_NONE = 0,     /* 受付を継続 */
    APP_EV_COMMITTED,    /* イベント表が確定した */
    APP_EV_STARTED,      /* START 受理。呼び出し側は実行を開始する */
    APP_EV_REJECTED,     /* セッション peer 自身の検証失敗 */
    APP_EV_WRONG_PEER,   /* 別 peer のフレーム。状態は不変 */
    APP_EV_BUSY,         /* 実行中の追加フレーム。状態は不変 */
    APP_EV_STOPPED       /* STOP 受理（実行中だったかは呼び出し側が知る） */
} app_event_t;

typedef struct {
    tb_t tb;
    tb_result_t last_result;
    uint32_t frames;
    int started;
    /* セッション管理 */
    uint32_t session_peer;   /* 固定された送信元トークン */
    int      session_active; /* BEGIN から送出完了まで */
    uint32_t wrong_peer_frames;
    uint32_t busy_frames;
} ra8d_sim_app_t;

/* ev_storage／word_storage は呼び出し側が用意する
 * （実機では SRAM 配置、ホストでは静的配列） */
void app_init(ra8d_sim_app_t * app, ev_t * ev_storage, uint32_t ev_cap,
              uint16_t * word_storage, uint32_t word_cap);

/* 完全な1フレームを投入する（peer トークンなし＝従来動作） */
app_event_t app_feed(ra8d_sim_app_t * app, const uint8_t * frame,
                     uint32_t len);

/* peer トークンつき投入。トークンは媒体側が送信元から
 * 導く不透明な値（udp_io の udp_peer_token 等） */
app_event_t app_feed_from(ra8d_sim_app_t * app, uint32_t peer,
                          const uint8_t * frame, uint32_t len);

/* 送出完了後のセッション終了。構築器を初期化し直し、
 * 次のセッションを受け付ける */
void app_session_close(ra8d_sim_app_t * app);

/* 未確定転送の失効（受信タイムアウト時）。
 * 破棄したら 1、開始済みで破棄できない場合は 0 */
int app_expire_staging(ra8d_sim_app_t * app);

/* 構築器の強制初期化（glue の失効判定が使う）。
 * 初期化したら 1 を返す */
int app_force_reset(ra8d_sim_app_t * app);

/* EXECLOG 送出：eng の実行記録をチャンク化して emit へ渡す。
 * terminate != 0 のとき、記録0件の終端フレームを最後に送る
 * （UDP 回収側の終了判定。ファイル媒体では不要）。
 * 戻り値：送出した記録件数 */
typedef int (*app_emit_t)(void * ctx, const uint8_t * frame, uint32_t len);
uint32_t app_emit_execlog(ra8d_sim_app_t * app, engine_t * eng,
                          app_emit_t emit, void * ctx, int terminate);

/* time_div 版：エンジン時刻がワイヤの µs と異なる単位系
 * （RA8D の GPT カウント等）の場合、記録の scheduled／
 * executed／delay を time_div で割ってから送出する。
 * app_emit_execlog は time_div = 1 の同等呼び出し */
uint32_t app_emit_execlog2(ra8d_sim_app_t * app, engine_t * eng,
                           app_emit_t emit, void * ctx, int terminate,
                           uint32_t time_div);

/* repeat_first 版：送出がすべて成功したとき、先頭フレーム
 * （開始位置 0）を終端フレームの後にもう一度送る。バーストの
 * 先頭データグラムは、相手アドレスの解決などスタック側の事情
 * で失われることがある（実機で観測）。受信側は記録を開始位置
 * のインデックスで保持するため、重複は無害であり、先頭の喪失
 * だけが全体を不完全にする。app_emit_execlog2 は
 * repeat_first = 0 の同等呼び出し */
uint32_t app_emit_execlog3(ra8d_sim_app_t * app, engine_t * eng,
                           app_emit_t emit, void * ctx, int terminate,
                           uint32_t time_div, int repeat_first);

/* 集計送出：EXECLOG の後に集計フレーム（SEQ_TYPE_LOGSUM）を
 * 1フレーム送る。詳細に残らなかった分を含む全件集計を PC 側の
 * 判定に使うためのもの。時刻・遅延は execlog と同じく
 * time_div で割る。tier3_mode は記録方式の別（0=従来、1=3段階）。
 * 戻り値：送出したら 1、失敗したら 0 */
uint32_t app_emit_logsummary(ra8d_sim_app_t * app, engine_t * eng,
                             app_emit_t emit, void * ctx,
                             uint32_t time_div, int tier3_mode);

#endif /* RA8D_SIM_APP_H */
