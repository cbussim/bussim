/*
 * table_builder.h - 受信側のイベント表構築（RA8D／ホスト共通）
 *
 * SEQ フレーム列を受け取り、検証しながらイベント表と領域
 * データを構築する。確定（commit）は SEQ_END で総数と
 * CRC32（表・データ）が一致したときだけ行う。異常があれば
 * 状態を ERROR にして安全停止し、部分的な表を実行に渡さない。
 *
 * 検証するもの：
 *  - フレームの CRC-16・長さ・同期（seq_frame_parse）
 *  - 手順（BEGIN→DATA/RDATA→END の順序、DATA の開始位置の連続性）
 *  - 容量（BEGIN 宣言時点で上限と比較。超過は即拒否）
 *  - 記録の seq_id が記述子の区画と一致すること
 *  - END での総数一致と CRC32 一致
 *  - START フレームの CRC32 照合（実行開始の前提条件）
 *
 * バッファは呼び出し側が与える（RA8D では SRAM 案A の領域）。
 * ここでは動的確保をしない。
 */
#ifndef TABLE_BUILDER_H
#define TABLE_BUILDER_H

#include "seq_codec.h"

typedef enum {
    TB_OK = 0,
    TB_COMMITTED,        /* END 検証を通過し確定した */
    TB_ERR_FRAME,        /* フレーム形式／CRC16 不正 */
    TB_ERR_STATE,        /* 手順違反（BEGIN 前の DATA 等） */
    TB_ERR_CAPACITY,     /* 宣言数が受信側の上限を超過 */
    TB_ERR_ORDER,        /* DATA の開始位置が連続していない */
    TB_ERR_SEQID,        /* 記録の seq_id が区画と不一致 */
    TB_ERR_COUNT,        /* END の総数が宣言と不一致 */
    TB_ERR_TABLECRC,     /* イベント表 CRC32 不一致 */
    TB_ERR_DATACRC,      /* 領域データ CRC32 不一致 */
    TB_ERR_STARTCRC,     /* START の CRC32 が確定内容と不一致 */
    TB_ERR_TYPE          /* 未対応のフレーム種別 */
} tb_result_t;

typedef enum { TB_ST_IDLE = 0, TB_ST_RECEIVING, TB_ST_COMMITTED, TB_ST_ERROR } tb_state_t;

typedef struct {
    /* 呼び出し側のバッファ */
    ev_t * ev_buf;
    uint32_t ev_cap;
    uint16_t * word_buf;
    uint32_t word_cap;
    /* 構築状態 */
    tb_state_t state;
    seq_begin_t begin;
    seq_desc_t descs[SEQ_MAX_SEQS];   /* BEGIN から変換したエンジン形 */
    uint32_t ev_received;
    uint32_t words_received;
    uint32_t run_crc_table;   /* 受信したワイヤレコード列の CRC32 */
    uint32_t run_crc_data;    /* 受信した語バイト列の CRC32 */
    uint32_t seq_cursor[SEQ_MAX_SEQS];  /* 記述子ごとの受信数 */
    tb_result_t last_error;
} tb_t;

void tb_init(tb_t * tb, ev_t * ev_buf, uint32_t ev_cap,
             uint16_t * word_buf, uint32_t word_cap);

/* 1フレーム（完全形）を投入する。戻り値は tb_result_t。
 * START フレームは確定後のみ受け付け、CRC 照合を行う。 */
tb_result_t tb_frame(tb_t * tb, const uint8_t * frame, uint32_t frame_len);

/* 確定後にエンジンへ渡すためのアクセサ */
uint32_t tb_seq_count(const tb_t * tb);
const seq_desc_t * tb_descs(const tb_t * tb);        /* 静的領域（内部で保持） */
const ev_t * tb_seq_events(const tb_t * tb, uint32_t desc_idx, uint32_t * count);
uint32_t tb_region_count(const tb_t * tb);
uint16_t tb_region_id(const tb_t * tb, uint32_t idx);
uint32_t tb_region_capacity(const tb_t * tb, uint32_t idx);
uint32_t tb_region_generation(const tb_t * tb, uint32_t idx);
const uint16_t * tb_region_words(const tb_t * tb, uint32_t idx, uint32_t * loaded);

#endif /* TABLE_BUILDER_H */
