/*
 * seq_sender.h - 送信側（PC）のフレーム列生成
 *
 * 生成済みシーケンスを v0.5 フレーム列に変換して sink へ
 * 順に渡す。媒体（ファイル／UDP）は sink の実装側の関心事で
 * あり、ここはフレーム列の生成だけを行う。
 *
 * 送出順： SEQ_BEGIN → SEQ_DATA（全イベント）→
 *         SEQ_RDATA（全領域）→ SEQ_END → START
 * CRC32 は BEGIN に宣言し、受信側が END で照合する。
 */
#ifndef SEQ_SENDER_H
#define SEQ_SENDER_H

#include "seq_codec.h"
#include "seqgen.h"
#include "seqgen_template.h"

typedef int (*seq_sink_t)(void * ctx, const uint8_t * frame, uint32_t len);

/* 送出する 1 シーケンス分の区間（イベント列は記述子の並び順） */
typedef struct
{
    uint8_t        seq_id;
    uint8_t        arb_prio;
    const ev_t    *events;
    uint32_t       n_events;
    uint64_t       budget_max_events;
    uint32_t       progress_window;
} seq_span_t;

/* 汎用形：任意の区間列＋単一領域（id 0、世代 1）を送る。
 * 0=成功。CRC は区間の並び順のレコード列と語列について取る。 */
int seq_send_spans(seq_sink_t sink, void * ctx,
                   const seq_span_t * spans, uint32_t n_spans,
                   const uint16_t * words, uint32_t n_words,
                   uint32_t * table_crc_out, uint32_t * data_crc_out);

/* 0=成功。gen は descs（3件）と events／words を保持していること。
 * region は単一（id 0、容量 = n_words、世代 = 1）。 */
int seq_send_all(seq_sink_t sink, void * ctx, const seqgen_out_t * gen,
                 uint32_t * table_crc_out, uint32_t * data_crc_out);

/* テンプレート方式の送出：feeder（seq_id 1、ベース列）、
 * 差分列（SEQ_TEMPLATE_DIFF_SEQ_ID）、セクタ（2）、健全性（3）の
 * 4 区間と、保持形の語列（領域 0）を送る。0=成功。 */
int seq_send_template(seq_sink_t sink, void * ctx,
                      const seqgen_template_out_t * gen,
                      uint32_t * table_crc_out, uint32_t * data_crc_out);

#endif /* SEQ_SENDER_H */
