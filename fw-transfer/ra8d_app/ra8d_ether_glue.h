/*
 * ra8d_ether_glue.h -- 統合層（glue）と UDP シムの相互インタフェース
 *
 * 旧来は glue 側（ra8d_ether_glue.c）とシム側（ra8d_udp_shim.c）が
 * 互いの関数を各 .c 内の extern 宣言で参照しており、定義側に宣言が
 * 届かないため -Wmissing-declarations の対象になっていた。本ヘッダに
 * 宣言を一本化する（2026-11-19、正式ビルド警告の解消）。
 *
 * 方向:
 *   glue → シムが使うもの: glue_init / glue_poll / glue_rx_frame / glue_status
 *   シム → glue が使うもの: glue_udp_send / glue_last_peer_token / glue_now_counts
 */
#ifndef RA8D_ETHER_GLUE_H
#define RA8D_ETHER_GLUE_H

#include <stdint.h>

/* glue の状態スナップショット（glue_status で取得） */
typedef struct {
    int      running;        /* エンジン実行中 */
    int      table_loaded;   /* sim_app へ表を渡し済み */
    uint32_t sink_records;   /* ストリームで受けた記録数 */
    int      sink_diverged;  /* 送出時に総件数と不一致だった */
    int64_t  start_delay;    /* 受理→開始（エンジンカウント） */
} glue_status_t;

/* --- 実装: ra8d_ether_glue.c --- */
void glue_init(void);
void glue_poll(void);
void glue_rx_frame(const uint8_t * frame, uint32_t len);
void glue_status(glue_status_t * out);
/* セッションが確立していれば 1 を返し、*token_out にセッション
 * peer のトークンを入れる。媒体層が送信先の固定に使う (A-4) */
int  glue_session_peer(uint32_t * token_out);

/* --- 実装: ra8d_udp_shim.c --- */
int      glue_udp_send(const uint8_t * frame, uint32_t len);
uint32_t glue_last_peer_token(void);
uint64_t glue_now_counts(void);   /* バックエンドと同一時計 */
/* セッション相手へのアドレス解決を先行させる（START 受理時）。
 * 実行後の戻りバーストの先頭が、未解決アドレスへの初回送信と
 * してスタックに消費されることを防ぐ。ホスト側のリンクでは
 * glue 側の弱い既定（何もしない）が使われる */
void     glue_prime_peer(void);

#endif /* RA8D_ETHER_GLUE_H */
