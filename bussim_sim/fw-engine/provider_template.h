/*
 * provider_template.h -- テンプレート繰り返し供給元（実機側）
 *
 * 「単一ベース＋差分＋ID 規則生成」の供給側。保持した 90° 分の
 * ベース列＋差分列から 4 象限の feeder 列を構成して返す。
 * シナリオ定義は seqgen_template（PC 側正本生成）と対になる。
 *
 * 構成規則：
 *  - 象限 q（0..3）。ピーク象限は q 偶数（L1/L3）。
 *  - ピーク象限では、ベースの指定機メッセージ（PRESENT＋WAIT の
 *    対）を読み飛ばし、差分列のメッセージを時刻順に差し込む。
 *    同値時刻はベースを先にする（2 ポインタマージ、実行時ソート
 *    なし。窓境界の扱いはこの規則で定まる）。
 *  - 差分から出したイベントには EV_FLAG_PEAK_WINDOW を立てる。
 *    ログ側のピーク判定はこの属性が正本（独自計算しない）。
 *  - ID 規則：象限の最初のイベントを出す前に、その象限の頭
 *    (q+1)×100,000 を語バッファの全メッセージの tx に行き渡らせ、
 *    w1..w6 を導出し直す（差分量の加算で実施し、reset で巻き戻す）。
 *    ベース列の最後の WAIT_SERVED が消費されてから次の象限の
 *    最初のイベントが取り込まれるため、提示中の語と重ならない。
 *  - 4 象限の後に EV_END（ev_id 30000）を 1 つ出し、次に
 *    EVSRC_END を返す。
 */
#ifndef PROVIDER_TEMPLATE_H
#define PROVIDER_TEMPLATE_H

#include "engine.h"

typedef struct
{
    /* 保持データ（seqgen_template の保持形と同形） */
    const ev_t *base_events;  uint32_t n_base_events;
    const ev_t *diff_events;  uint32_t n_diff_events;
    const uint8_t *skip_bits; uint32_t n_base_msgs;
    uint16_t *words;          uint32_t n_words;
    uint32_t words_per_msg;
    uint64_t quadrant_us;     /* scan_us / 4 */
    uint64_t scan_us;

    /* 実行状態 */
    int      quadrant;        /* 0..3、4 = END 済み */
    uint32_t bi, di;          /* ブロック内のイベント位置（常に対の先頭） */
    int      head_applied;    /* 適用済みの頭（0 = 保持形のまま） */
    int      end_sent;
    int      wait_pending;    /* 直前の PRESENT の WAIT が残っている */
    int      wait_from_diff;  /* その WAIT の出所 */
} provider_template_t;

void provider_template_init(provider_template_t *p,
                            const ev_t *base_events, uint32_t n_base_events,
                            const ev_t *diff_events, uint32_t n_diff_events,
                            const uint8_t *skip_bits, uint32_t n_base_msgs,
                            uint16_t *words, uint32_t n_words,
                            uint32_t words_per_msg,
                            uint64_t scan_us);

/* event_source_t として束ねる（ctx = p） */
void provider_template_source(provider_template_t *p, event_source_t *src_out);

#endif /* PROVIDER_TEMPLATE_H */
