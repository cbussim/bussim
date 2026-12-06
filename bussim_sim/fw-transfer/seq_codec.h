/*
 * seq_codec.h - v0.5 フレームの符号化／復号（ハード非依存）
 *
 * 送信側（PC）と受信側（装置）の双方が同じコードを使う。
 * 1フレーム単位の API：呼び出し側が転送媒体（ファイル／UDP／
 * ソケット）からフレーム境界を切り出して渡す。
 */
#ifndef SEQ_CODEC_H
#define SEQ_CODEC_H

#include "seqwire.h"
#include "../fw-engine/engine.h"   /* ev_t / seq_desc_t / exec_log_t */

/* ---- LE 読み書き ---- */
void     seq_put_u16(uint8_t * p, uint16_t v);
void     seq_put_u32(uint8_t * p, uint32_t v);
void     seq_put_u64(uint8_t * p, uint64_t v);
uint16_t seq_get_u16(const uint8_t * p);
uint32_t seq_get_u32(const uint8_t * p);
uint64_t seq_get_u64(const uint8_t * p);

/* ---- フレーム ----
 * seq_frame_build: out に完全なフレームを書く。戻り値はフレーム長。
 *   out の容量が不足する場合は 0。
 * seq_frame_parse: buf 先頭の1フレームを検証する（同期・長さ・CRC16）。
 *   成功で SEQ_OK、*consumed にフレーム長、type/payload を返す。
 */
#define SEQ_OK            0
#define SEQ_ERR_SHORT   (-1)  /* バッファ不足（もっとデータが要る） */
#define SEQ_ERR_SYNC    (-2)
#define SEQ_ERR_LENGTH  (-3)
#define SEQ_ERR_CRC     (-4)

uint32_t seq_frame_build(uint8_t * out, uint32_t out_cap,
                         uint8_t type, const uint8_t * payload, uint32_t plen);
int seq_frame_parse(const uint8_t * buf, uint32_t len,
                    uint8_t * type_out, const uint8_t ** payload_out,
                    uint32_t * plen_out, uint32_t * consumed_out);

/* ---- イベントレコード（48バイト）の詰め／戻し ----
 * generation はワイヤに無い（領域単位で BEGIN が宣言）。
 * unpack 時は 0 を入れ、構築側が領域の世代で補う。
 * ev_t 自身は seq_id を保持しないため、pack では引数で受ける
 * （ワイヤ上の seq_id は受信側の区画照合に使う）。
 */
void seq_rec_pack(const ev_t * ev, uint8_t seq_id, uint8_t out[SEQ_REC_SIZE]);
void seq_rec_unpack(const uint8_t in[SEQ_REC_SIZE], ev_t * ev);

/* ---- 実行記録レコード（40バイト） ---- */
void seq_logrec_pack(const exec_log_t * lg, uint8_t out[SEQ_LOGREC_SIZE]);
void seq_logrec_unpack(const uint8_t in[SEQ_LOGREC_SIZE], exec_log_t * lg);

/* 集計（engine_log_summary_t）のワイヤ変換。配置は seqwire.h の
 * SEQ_LOGSUM_SIZE の注記。tier3_mode は記録方式の別（0=従来、
 * 1=3段階）で、集計本体には含まれないため別引数で運ぶ */
void seq_logsum_pack(const engine_log_summary_t * sm, int tier3_mode,
                     uint8_t out[SEQ_LOGSUM_SIZE]);
void seq_logsum_unpack(const uint8_t in[SEQ_LOGSUM_SIZE],
                       engine_log_summary_t * sm, int * tier3_mode);

/* ---- SEQ_BEGIN の内容 ----
 * 記述子と領域宣言は固定上限つきで運ぶ（エンジンの上限に合わせる）。
 */
#define SEQ_MAX_SEQS    ENGINE_MAX_SEQ
#define SEQ_MAX_REGIONS ENGINE_MAX_REGION

typedef struct {
    uint8_t  seq_id;
    uint8_t  arb_prio;
    uint32_t n_events;
    uint64_t budget_max_events;
    uint32_t progress_window;
} seq_wire_desc_t;

typedef struct {
    uint16_t region_id;
    uint32_t capacity_words;
    uint32_t generation;
} seq_wire_region_t;

typedef struct {
    uint32_t total_events;
    uint32_t total_words;
    uint32_t table_crc32;   /* ワイヤレコード列（総数ぶん連結）の CRC32 */
    uint32_t data_crc32;    /* 全領域の語バイト列（領域順）の CRC32 */
    uint16_t n_seqs;
    uint16_t n_regions;
    seq_wire_desc_t   descs[SEQ_MAX_SEQS];
    seq_wire_region_t regions[SEQ_MAX_REGIONS];
} seq_begin_t;

/* SEQ_BEGIN ペイロードの符号化／復号。戻り値： バイト数／0=不正 */
uint32_t seq_begin_encode(const seq_begin_t * b, uint8_t * out, uint32_t cap);
int      seq_begin_decode(const uint8_t * p, uint32_t len, seq_begin_t * b);

#endif /* SEQ_CODEC_H */
