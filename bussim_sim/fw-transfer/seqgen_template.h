/*
 * seqgen_template.h -- テンプレート方式シナリオの構成的生成（PC 側正本）
 *
 * standard-900 の容量対策として採用した「単一ベース＋差分＋ID 規則
 * 生成」の生成器。シナリオは 360° を乱数配置するのではなく、
 * 90°（1 quadrant）の構成から定義する：
 *
 *  - ベース：非ピーク象限の形。225 機を大セクタ（中心 ±22.5°）に
 *    配置し、小セクタ窓の方位範囲は全機とも避ける。
 *  - 差分：先頭 86 機（指定機）分を小セクタ窓（中心 ±11.75°、
 *    幅 3.5°）に配置したもの。ピーク象限（L1/L3）では、指定機の
 *    ベース分を差し替えて差分を使う。
 *  - ID 規則：語データのカウンタ（案A の tx）に、提示時に象限の
 *    頭 (quadrant+1)×100,000 を加える。ベース側 tx はブロック内の
 *    通し番号、差分側は 50,000 起点とし、(頭, tx) でスキャン全体に
 *    一意になる。
 *  - スイープ：象限内のリプライ通し件数が 8 の倍数に達するたびに、
 *    その機の列の直後へ 1 通挿入する（ブロックごとに数える）。
 *
 * 本生成器は「保持形」（ベース＋差分のイベント列と語列）と
 * 「正本形」（4 象限へ展開した全イベント列と提示語列）の両方を
 * 出す。実機の供給元（provider_template）は保持形から展開し、
 * 正本形は照合（全イベント機械一致）の基準になる。
 */
#ifndef SEQGEN_TEMPLATE_H
#define SEQGEN_TEMPLATE_H

#include "seqgen.h"   /* seqgen_cfg_t を共用する */

typedef struct
{
    /* 保持形 */
    ev_t    *base_events;  uint32_t n_base_events;
    ev_t    *diff_events;  uint32_t n_diff_events;
    uint16_t *words;       uint32_t n_words;        /* base 語＋diff 語（連結） */
    uint32_t base_words;                            /* base ブロックの語数 */
    uint8_t *skip_bits;    uint32_t n_base_msgs;    /* 指定機メッセージの差し替え */
    /* 正本形（展開結果） */
    ev_t    *canon_events; uint32_t n_canon_events; /* feeder 列のみ（END 含む） */
    uint16_t *canon_words; uint32_t n_canon_words;  /* 提示順の語列 */
    /* セクタ／健全性（従来通り全スキャンの表形式） */
    ev_t    *sector_events; uint32_t n_sector_events;
    ev_t    *health_events; uint32_t n_health_events;
    /* 寸法の要約 */
    uint32_t n_msgs_total;   /* 正本のメッセージ総数（提示回数） */
} seqgen_template_out_t;

/* 容量は呼び出し側が確保する。events_cap / words_cap は、
 * out の各配列すべてに同じ値で確保されているものとして扱う
 * （最も大きい正本形に合わせること。900 機・6 回では events
 * 32,768、words 65,536 で十分）。0 = 成功、負数 = 容量不足等。 */
int seqgen_template_generate(const seqgen_cfg_t *cfg,
                             seqgen_template_out_t *out,
                             uint32_t events_cap, uint32_t words_cap);

/* 指定機（差し替え対象）かどうか：メッセージ番号 → ビット */
int seqgen_template_msg_skipped(const seqgen_template_out_t *out,
                                uint32_t base_msg_idx);

#endif /* SEQGEN_TEMPLATE_H */
