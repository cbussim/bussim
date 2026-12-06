/*
 * ra8d_udp_shim.h -- 実機側 UDP 媒体シム（FreeRTOS+TCP）の公開 API
 *
 * ra8d_udp_shim_start() と、起動側から読み出せるネットワーク
 * 起動状態（ra8d_udp_shim_status）を提供する。
 *
 * 起動状態を設けた理由（2026-11-15、r8 レビューの指摘）：
 * 受信タスクの生成成功は、ソケット生成・bind の成功を意味
 * しない。旧実装では受信タスク内でソケット生成や bind が
 * 失敗してもタスクが終了するだけで、起動側は最終ステージ
 * 到達＝起動成功と誤認し得た。本 API により、起動側は
 * 「UDP ポートが待ち受け状態（LISTENING）にある」ことを
 * 起動完了の条件として判別できる。
 */
#ifndef RA8D_UDP_SHIM_H
#define RA8D_UDP_SHIM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ネットワーク起動状態（ra8d_udp_shim_status_t.state） */
enum
{
    SHIM_NET_NOT_STARTED = 0,   /* start 未呼出し */
    SHIM_NET_WAITING     = 1,   /* ネットワーク確立待ち（受信タスク内） */
    SHIM_NET_LISTENING   = 2,   /* ソケット生成・bind 完了、受信可能 */
    SHIM_NET_FAILED      = 3    /* ソケット生成または bind に失敗 */
};

/* 失敗箇所（ra8d_udp_shim_status_t.fail_step） */
enum
{
    SHIM_NET_FAIL_NONE   = 0,
    SHIM_NET_FAIL_SOCKET = 1,   /* FreeRTOS_socket が無効値を返した */
    SHIM_NET_FAIL_BIND   = 2    /* FreeRTOS_bind が 0 以外を返した */
};

/* ra8d_udp_shim_start() の戻り値 */
enum
{
    SHIM_START_OK           =  0,   /* LISTENING 到達 */
    SHIM_START_ERR_TASK     = -1,   /* 受信タスク生成失敗 */
    SHIM_START_ERR_FAILED   = -2,   /* 受信タスクが FAILED を報告
                                     * （内訳は status で識別） */
    SHIM_START_ERR_TIMEOUT  = -3    /* 有界待ちの時間切れ。状態は
                                     * WAITING のまま残り、status で
                                     * 経過を観測できる */
};

typedef struct
{
    int      state;       /* SHIM_NET_* */
    int      fail_step;   /* SHIM_NET_FAIL_*（FAILED のとき有効） */
    int32_t  fail_value;  /* 失敗した呼出しの戻り値そのもの。
                           * bind は +TCP の戻り値（負の errno 形式）、
                           * socket は無効ソケット値を int32_t で
                           * 表した -1 */
    uint32_t wait_ticks;  /* ネットワーク確立待ちの経過ティック
                           * （WAITING 中は更新され続ける。LISTENING
                           * 到達後は待ち時間の合計） */
} ra8d_udp_shim_status_t;

/* 受信タスクを生成し、LISTENING または FAILED の確定まで
 * 有界時間（SHIM_START_WAIT_MS、実装上の選択値であり仕様値
 * ではない）だけ待つ。戻り値は SHIM_START_*。
 * 0（LISTENING）以外で戻った場合、起動側は通常動作へ進んで
 * はいけない（詳細は ra8d_udp_shim_status で識別する） */
int ra8d_udp_shim_start(void);

/* 現在のネットワーク起動状態を読み出す。デバッガからも
 * 読める静的状態の写しであり、呼出しはどの文脈からでもよい */
void ra8d_udp_shim_status(ra8d_udp_shim_status_t * out);

#ifdef __cplusplus
}
#endif

#endif /* RA8D_UDP_SHIM_H */
