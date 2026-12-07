/*
 * backend_host.h -- ホスト検証用の模擬バックエンド
 *
 * - 時刻：幅 width_bits の生カウンタ＋折り返しエポックで64ビット
 *   論理時刻を作る（architecture §2.4 の拡張方式そのもの）。
 *   テストでは幅を8ビット等に狭め、折り返しを頻発させて検証する。
 * - 相手側：提示された区間を rate（語/カウント）で読み進める模擬。
 * - IRQ線の状態と、提示の履歴をテストから参照できる。
 */
#ifndef SIM_BACKEND_HOST_H
#define SIM_BACKEND_HOST_H

#include "engine.h"

#define HOST_MAX_PRESENT_LOG 256
#define HOST_MAX_IRQ_LOG 128

typedef struct
{
    uint32_t width_bits;
    uint64_t raw;
    uint64_t epoch;
    double   rate;          /* 語/カウント */
    double   consume_acc;
    bool     peer_enabled;
    bool     present_active;
    uint32_t present_len;
    uint32_t present_done;
    uint64_t served;
    uint64_t present_base;  /* 現在の提示が始まった時点の served */
    uint64_t started_at;    /* 現在の提示が始まった論理時刻 */
    int      irq[16];
    /* 出力信号の遷移記録（テスト用）：線・値・論理時刻 */
    struct { int line, value; uint64_t at; } irq_log[HOST_MAX_IRQ_LOG];
    int      n_irq_log;
    struct { uint16_t region; uint32_t offset, length; uint64_t at; } presents[HOST_MAX_PRESENT_LOG];
    int      n_presents;
    int      arm_count;
    uint16_t arm_region;
    uint32_t arm_offset, arm_length;
    uint64_t arm_at;        /* アーミング対象の予定時刻 */
    uint64_t arm_now;       /* アーミングした時刻 */
} host_backend_t;

void host_backend_init(host_backend_t *hb, uint32_t width_bits, double rate);
backend_t host_backend_iface(host_backend_t *hb);
void host_backend_advance(host_backend_t *hb, uint64_t dt);
uint64_t host_backend_now(host_backend_t *hb);

#endif /* SIM_BACKEND_HOST_H */
