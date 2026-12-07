/*
 * seqwire.h - プロトコル v0.5 のワイヤ定義（PC／ホスト／RA8D 共通）
 *
 * フレーム形式は v0.3 から不変（protocol.md）：
 *   同期 0xAA 0x55｜種別 u8｜長さ u16 LE（ペイロード長、最大4096）
 *   ｜ペイロード｜CRC-16/CCITT（種別〜ペイロード末尾、LE）
 *
 * v0.5 の追加（simulator-architecture.md §8）：
 *   0x16 SEQ 系（イベント表転送）、0x20 START（CRC32 保持形）、
 *   0x21 STOP、0x36 EXECLOG（実行記録の回収）
 *
 * イベントのワイヤレコードは 48 バイト固定長とする。
 * 仕様書 §2.1 の「32バイト想定」は、その箇条書きのフィールド
 * 合計（43バイト超）と両立しないため、実装確定として 48 バイトに
 * 定めた（全フィールドを欠落なく運ぶ最小の整列形）。
 * generation（世代番号）はレコードに含めず、領域ごとに
 * SEQ_BEGIN で宣言し、受信側が PRESENT イベントへ補う
 * （エンジンの世代照合は領域単位で等価になる）。
 */
#ifndef SEQWIRE_H
#define SEQWIRE_H

#include <stdint.h>

#define SEQ_SYNC0        0xAAu
#define SEQ_SYNC1        0x55u
#define SEQ_MAX_PAYLOAD  4096u
#define SEQ_FRAME_OVERHEAD 7u   /* sync2 + type1 + len2 + crc2 */

#define SEQ_TYPE_SEQ     0x16u  /* SEQ_BEGIN/DATA/RDATA/END（サブ種別で区別） */
#define SEQ_TYPE_START   0x20u
#define SEQ_TYPE_STOP    0x21u
#define SEQ_TYPE_EXECLOG 0x36u
#define SEQ_TYPE_LOGSUM  0x37u  /* 実行記録の集計（EXECLOG の後に1フレーム） */

#define SEQ_SUB_BEGIN    0x01u
#define SEQ_SUB_DATA     0x02u  /* イベントレコード */
#define SEQ_SUB_RDATA    0x03u  /* 領域データ（語列） */
#define SEQ_SUB_END      0x04u

/* テンプレート方式の差分列に割り当てる seq_id。装置側はこの列を
 * 単独では実行せず、feeder 列（seq_id 1）と組み合わせて供給元を
 * 構成する（template_compose）。 */
#define SEQ_TEMPLATE_DIFF_SEQ_ID 0x54u

/* ワイヤレコード（48バイト、すべて little-endian）
 *  0 ev_id u32 / 4 seq_id u8 / 5 time_kind u8 / 6 action u8 /
 *  7 cond u8 / 8 time u64 / 16 region u16 / 18 prov u8 /
 * 19 flags u8（イベント属性。旧版は reserved で 0） /
 * 20 offset u32 / 24 length u32 / 28 target u32 /
 * 32 aux u32 / 36 src_ref u32 / 40 cond_val u64
 */
#define SEQ_REC_SIZE     48u
#define SEQ_DATA_MAX_RECS 80u   /* 7 + 80*48 = 3847 <= 4096 */
#define SEQ_RDATA_MAX_WORDS 2000u

/* 実行記録のワイヤ形（40バイト、exec_log_t の実フィールド）
 *  0 ev_id u32 / 4 seq_id u8 / 5 action u8 / 6 result u8 / 7 prov u8 /
 *  8 scheduled u64 / 16 executed u64 / 24 delay i64 / 32 src_ref u32 /
 * 36 flags u8（記録フラグ。旧版は 0 埋め） / 37..39 予備
 */
#define SEQ_LOGREC_SIZE  40u
#define SEQ_LOG_MAX_RECS 36u   /* 7 + 6 + 36*40 = 1453 <= 1472 (UDP payload limit) */

/* 集計フレームのペイロード（148バイト固定、すべて little-endian）。
 * 詳細記録に残らなかった分も含む全件の集計（engine_log_summary_t）。
 * EXECLOG の終端フレームの直後に1フレームだけ送る。旧版の PC は
 * 未知の種別として読み飛ばすため、既存フローへの影響はない。
 * 時刻・遅延は EXECLOG 記録と同じ time_div で割った値を入れる。
 *  0 total u32 / 4 abnormal_total u32 / 8 max_delay i64 /
 * 16 max_delay_time u64 / 24 first_abnormal_time u64 /
 * 32 last_abnormal_time u64 / 40 max_delay_ev_id u32 /
 * 44 abnormal_detail_recorded u32 / 48 abnormal_detail_in_peak u32 /
 * 52 abnormal_detail_dropped u32 / 56 peak_detail_recorded u32 /
 * 60 per_result[10] u32 / 100 abnormal_per_result[10] u32 /
 * 140 flags u8（bit0 detail_overflow、bit1 tier3 記録方式） /
 * 141..147 予備（0）
 */
#define SEQ_LOGSUM_SIZE  148u
#define SEQ_LOGSUM_FLAG_OVERFLOW (1u << 0)
#define SEQ_LOGSUM_FLAG_TIER3    (1u << 1)

/* CRC-32（IEEE、表なしビット演算。チェック値："123456789" -> 0xCBF43926） */
uint32_t seq_crc32_update(uint32_t crc, const uint8_t * data, uint32_t len);
uint32_t seq_crc32(const uint8_t * data, uint32_t len);

/* CRC-16/CCITT（多項式 0x1021、初期値 0xFFFF。
 * busmock_crc16_ccitt と同一。チェック値："123456789" -> 0x29B1） */
uint16_t seq_crc16(const uint8_t * data, uint32_t len);

#endif /* SEQWIRE_H */
