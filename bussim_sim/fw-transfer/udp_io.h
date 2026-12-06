/*
 * udp_io.h - v0.5 フレーム列のデータグラム転送（ホスト専用）
 *
 * 1フレーム＝1データグラムで送る。フレーム長は最大でも
 * SEQ_MAX_PAYLOAD＋オーバーヘッド（約4.1KB）で収まる。
 * 順序と到達は保証されないが、受信側は順序・CRC を検証して
 * 欠落を「構築失敗＝安全停止」として扱うため、欠落は
 * 誤動作にはならない（段階5計画）。
 *
 * 受信側は送信元（peer）を覚え、EXECLOG を同じ相手へ返す。
 *
 * 試験用代替（UDP_IO_UNIX）：この実行環境（サンドボックス）は
 * UDP の sendto を禁止している（EPERM）ため、ホスト往復試験
 * では AF_UNIX データグラムに差し替えて同じコード経路を
 * 検証する。フレーム境界・peer 応答・順序の扱いは同一で、
 * 差し替わるのはソケットのアドレス形式だけである。
 * 実 UDP 経路はベンチ／PC 上で再実行する（段階5報告書）。
 */
#ifndef UDP_IO_H
#define UDP_IO_H

#include <stdint.h>
#include <sys/socket.h>

typedef struct {
    int fd;
    struct sockaddr_storage peer;
    socklen_t peer_len;
    int has_peer;
#ifdef UDP_IO_UNIX
    char own_path[108];
#endif
} udp_chan_t;

/* 受信側：port に bind する */
int udp_bind_port(udp_chan_t * c, uint16_t port);
/* 送信側：host:port を peer とし、reply_port に bind する */
int udp_set_target(udp_chan_t * c, const char * host, uint16_t port,
                   uint16_t reply_port);
/* 1データグラム送る。0=成功 */
int udp_send_frame(udp_chan_t * c, const uint8_t * frame, uint32_t len);
/* 1データグラム受ける。戻り値：長さ、0=タイムアウト、負数=失敗。
 * 受信側では peer を送信元で更新する */
int udp_recv_frame(udp_chan_t * c, uint8_t * buf, uint32_t cap,
                   int timeout_ms);
void udp_close(udp_chan_t * c);

/* 現在の peer（送信元）から導く不透明なトークン。
 * セッション固定（同一送信元の識別）に使う */
uint32_t udp_peer_token(const udp_chan_t * c);

#endif /* UDP_IO_H */
