/*
 * template_compose.h -- テンプレート方式の装置側構成
 *
 * ロードされた表の中に差分列（SEQ_TEMPLATE_DIFF_SEQ_ID）が
 * あれば、feeder 列（seq_id 1）と差分列から供給元
 * （provider_template）を構成し、feeder の記述子を供給元方式に
 * 切り替えて、差分列の記述子を取り除く。あわせて 3 段階記録の
 * 異常詳細上限を容量から算出する：
 *   上限 = ENGINE_LOG_MAX − ピーク詳細の見込み − 予備 256
 *   ピーク詳細の見込み = 差分イベント数 × 2（ピーク象限の数）
 *
 * イベント時刻は呼び出し側の単位のまま扱う（グルーの GPT
 * カウント換算後でも、供給元は scan 時刻から象限幅を取るため
 * 単位に依存しない）。
 */
#ifndef TEMPLATE_COMPOSE_H
#define TEMPLATE_COMPOSE_H

#include "engine.h"
#include "provider_template.h"

int template_compose(seq_desc_t * descs, uint32_t * n_descs_io,
                     uint16_t * region0_words, uint32_t region0_loaded,
                     provider_template_t * prov, event_source_t * src_out,
                     uint8_t * skip_bits, uint32_t skip_bits_cap,
                     uint32_t * tier3_cap_out);

#endif /* TEMPLATE_COMPOSE_H */
