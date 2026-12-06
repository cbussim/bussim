/*
 * stub_check_gen.c -- PCスタブ対向用の投入フレーム列の生成器 (ホスト用)。
 *
 * AUTO_SEQ (bussim_sim の内蔵投入) と同じ表を、PC から投入する形の
 * フレーム列 (BEGIN / DATA / RDATA / END / START の5フレーム) にする。
 * 表: シーケンス1本、領域1個 (28語、世代1)、イベント9件
 *   PRESENT(0µs, offset 0) → IRQ_SET → PRESENT(60µs, offset 7) → IRQ_SET
 *   → PRESENT(120µs, offset 14) → IRQ_SET → PRESENT(180µs, offset 21)
 *   → IRQ_SET → END
 * 語列: 応答 (0xC) ・スイープ (0x8) を交互に各2通、種別ごとに
 * 通し番号 1 から。語1〜6 はパターン値 (AUTO_SEQ と同一)。
 *
 * ビルド・実行は run_host_interop.sh を参照。
 * 出力: pc-stub-check-pc-to-device.bin
 */
#include <stdio.h>
#include <string.h>
#include "seq_codec.h"

int main(void)
{
    static uint8_t frame[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    static uint8_t payload[SEQ_MAX_PAYLOAD];
    static uint8_t stream[16384];
    uint32_t slen = 0;
    FILE * bin = fopen("pc-stub-check-pc-to-device.bin", "wb");
    if (NULL == bin) { fprintf(stderr, "cannot open output\n"); return 1; }

    static const ev_t events[9] = {
        { .ev_id = 1, .time_kind = TK_ABS, .action = EV_PRESENT,
          .prov = PROV_CONFIG, .time = 0, .region = 0, .offset = 0,
          .length = 7, .generation = 1, .src_ref = 1 },
        { .ev_id = 2, .time_kind = TK_NONE, .action = EV_IRQ_SET,
          .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 2 },
        { .ev_id = 3, .time_kind = TK_ABS, .action = EV_PRESENT,
          .prov = PROV_CONFIG, .time = 60, .region = 0, .offset = 7,
          .length = 7, .generation = 1, .src_ref = 3 },
        { .ev_id = 4, .time_kind = TK_NONE, .action = EV_IRQ_SET,
          .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 4 },
        { .ev_id = 5, .time_kind = TK_ABS, .action = EV_PRESENT,
          .prov = PROV_CONFIG, .time = 120, .region = 0, .offset = 14,
          .length = 7, .generation = 1, .src_ref = 5 },
        { .ev_id = 6, .time_kind = TK_NONE, .action = EV_IRQ_SET,
          .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 6 },
        { .ev_id = 7, .time_kind = TK_ABS, .action = EV_PRESENT,
          .prov = PROV_CONFIG, .time = 180, .region = 0, .offset = 21,
          .length = 7, .generation = 1, .src_ref = 7 },
        { .ev_id = 8, .time_kind = TK_NONE, .action = EV_IRQ_SET,
          .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 8 },
        { .ev_id = 9, .time_kind = TK_NONE, .action = EV_END,
          .prov = PROV_CONFIG, .src_ref = 9 },
    };
    static const uint16_t words[28] = {
        0xC001, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
        0x8001, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
        0xC002, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
        0x8002, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
    };

    static uint8_t recs[9 * SEQ_REC_SIZE];
    for (int i = 0; i < 9; i++)
        seq_rec_pack(&events[i], 1, recs + i * SEQ_REC_SIZE);
    static uint8_t word_bytes[28 * 2];
    for (int i = 0; i < 28; i++) seq_put_u16(word_bytes + i * 2, words[i]);
    uint32_t tcrc = seq_crc32(recs, sizeof(recs));
    uint32_t dcrc = seq_crc32(word_bytes, sizeof(word_bytes));
    printf("table_crc32 = 0x%08x, data_crc32 = 0x%08x\n", tcrc, dcrc);

    /* ---- SEQ_BEGIN ---- */
    seq_begin_t b;
    memset(&b, 0, sizeof(b));
    b.total_events = 9; b.total_words = 28;
    b.table_crc32 = tcrc; b.data_crc32 = dcrc;
    b.n_seqs = 1; b.n_regions = 1;
    b.descs[0].seq_id = 1; b.descs[0].arb_prio = 0; b.descs[0].n_events = 9;
    b.descs[0].budget_max_events = 0; b.descs[0].progress_window = 0;
    b.regions[0].region_id = 0; b.regions[0].capacity_words = 28;
    b.regions[0].generation = 1;
    uint32_t plen = seq_begin_encode(&b, payload, sizeof(payload));
    uint32_t fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ,
                                  payload, plen);
    memcpy(stream + slen, frame, fl); slen += fl;

    /* ---- SEQ_DATA (9レコード一括) ---- */
    payload[0] = SEQ_SUB_DATA;
    seq_put_u32(payload + 1, 0);
    seq_put_u16(payload + 5, 9);
    memcpy(payload + 7, recs, sizeof(recs));
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload,
                         7u + (uint32_t) sizeof(recs));
    memcpy(stream + slen, frame, fl); slen += fl;

    /* ---- SEQ_RDATA (28語) ---- */
    payload[0] = SEQ_SUB_RDATA;
    seq_put_u16(payload + 1, 0);
    seq_put_u32(payload + 3, 0);
    seq_put_u16(payload + 7, 28);
    memcpy(payload + 9, word_bytes, sizeof(word_bytes));
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload,
                         9u + (uint32_t) sizeof(word_bytes));
    memcpy(stream + slen, frame, fl); slen += fl;

    /* ---- SEQ_END ---- */
    payload[0] = SEQ_SUB_END;
    seq_put_u32(payload + 1, 9);
    seq_put_u32(payload + 5, 28);
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload, 9u);
    memcpy(stream + slen, frame, fl); slen += fl;

    /* ---- START ---- */
    seq_put_u32(payload + 0, tcrc);
    seq_put_u32(payload + 4, dcrc);
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_START, payload, 8u);
    memcpy(stream + slen, frame, fl); slen += fl;

    fwrite(stream, 1, slen, bin);
    fclose(bin);
    printf("pc-to-device stream: %u bytes, 5 frames -> "
           "pc-stub-check-pc-to-device.bin\n", slen);
    return 0;
}
