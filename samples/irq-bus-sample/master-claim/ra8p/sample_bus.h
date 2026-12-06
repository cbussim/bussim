/* Bus communication architecture evaluation sample (RA8P: bus master).
 *
 * Shared state between the IRQ callbacks, the master thread (which
 * runs every bus cycle) and the report thread. The communication
 * layer moves content-independent blocks of 16-bit words; the word
 * encoding below belongs to the evaluation data design (the dummy
 * generator/verifier), not to the communication layer:
 *
 *   header word (idx 0): bits 15-14 = tag, bits 13-7 = block
 *                        sequence (mod 128), bits 6-0 = block length
 *   data word  (idx>=1): bits 15-14 = tag, bits 13-7 = block
 *                        sequence, bits 6-0 = word index
 *   tag: 1 = reply block (slave -> master), 2 = question block
 *        (master -> slave), 3 = parameter block (master -> slave),
 *        0 = status block (slave -> master, carries slave counters)
 */
#ifndef SAMPLE_BUS_H
#define SAMPLE_BUS_H

#include <stdint.h>

#define SAMPLE_TAG_STATUS     (0U)
#define SAMPLE_TAG_REPLY      (1U)
#define SAMPLE_TAG_QUESTION   (2U)
#define SAMPLE_TAG_PARAM      (3U)

static inline uint16_t sample_word(uint32_t tag, uint32_t seq, uint32_t idx_or_len)
{
    return (uint16_t) (((tag & 3U) << 14) | ((seq & 0x7FU) << 7) | (idx_or_len & 0x7FU));
}

extern volatile uint32_t g_sample_sector_count; /* IRQ0 callbacks (sector notifications) */
extern volatile uint32_t g_sample_irq_count;    /* IRQ2 callbacks (reply block starts) */

/* Master-side A direction (reply + status blocks received). */
extern volatile uint32_t g_sample_blk_a;        /* reply blocks completed */
extern volatile uint32_t g_sample_words_a;      /* reply words verified (excl. status) */
extern volatile uint32_t g_sample_words_a_total; /* all A words read (reply + status, matches slave ack) */
extern volatile uint32_t g_sample_ng_a;         /* reply/status framing or word mismatches */

/* Master-side B direction (question/parameter blocks sent). */
extern volatile uint32_t g_sample_blk_b;        /* B blocks completed */
extern volatile uint32_t g_sample_words_b;      /* B words written */

/* Slave status, decoded from status blocks. */
extern volatile uint32_t g_sample_st_blk_b;     /* B blocks the slave received */
extern volatile uint32_t g_sample_st_words_b;   /* B words the slave received */
extern volatile uint32_t g_sample_st_ng_b;      /* B word mismatches at the slave */
extern volatile uint32_t g_sample_st_anom;      /* slave anomalies (clear in wrong state, etc.) */
extern volatile uint32_t g_sample_st_to;        /* slave timeouts */

/* FIFO maximum occupancies (fifo-r1). The master's own two FIFOs,
 * and the slave's two, decoded from status blocks (words 7 and 8;
 * the status block is 9 words from fifo-r1). */
extern volatile uint32_t g_sample_fifo_a_max;     /* master A receive FIFO */
extern volatile uint32_t g_sample_fifo_b_max;     /* master B transmit FIFO */
extern volatile uint32_t g_sample_st_fifo_a_max;  /* slave A transmit FIFO */
extern volatile uint32_t g_sample_st_fifo_b_max;  /* slave B receive FIFO (ring) */

/* Bus claim (claim-r1, change spec 2026-12-01). The master claims
 * the bus for a B transfer by holding CLEAR Low; the slave decodes
 * its ring overrun count and offer abort count from status words
 * 9 and 10 (the status block is 11 words from claim-r1). */
extern volatile uint32_t g_sample_b_claim;         /* master bus claims for B */
extern volatile uint32_t g_sample_b_yield;    /* claims withdrawn (CLEAR edge, then VALID_A High) */
extern volatile uint32_t g_sample_b_defer;    /* gave up before claiming (no CLEAR edge) */
extern volatile uint32_t g_sample_final;      /* 1 after the end-of-run B collation */
extern volatile uint32_t g_sample_b_blk_diff; /* (blkB - stBlkB) mod 65536 at the end of run */
extern volatile uint32_t g_sample_b_word_diff;/* (wB - stWB) mod 65536 at the end of run */
#define SAMPLE_B_STOP_MS (300000U)            /* B generation stops here (adjustable) */
extern volatile uint32_t g_sample_st_ring_over;    /* slave ring overruns (words dropped on full) */
extern volatile uint32_t g_sample_st_offer_abort;  /* slave offer aborts (claim seen at offer) */

/* Slave counters decoded from status blocks (words 6 and 11;
 * the status block is 12 words). Word 6 is the slave's A word
 * ack count (WR edges while the slave owned the bus) and word
 * 11 its CLEAR claim count, both snapshotted at the end of the
 * A block just before the status block. The collation is
 * separate: the ack count against this side's total A words
 * read before the status block, the claim count against this
 * side's claim count saved at that same block end, each
 * compared mod 65536. */
extern volatile uint32_t g_sample_st_clear_ack;   /* slave A word acks (word 6) */
extern volatile uint32_t g_sample_st_clear_claim; /* slave CLEAR claim edges (word 11) */
extern volatile uint32_t g_sample_ack_diff;       /* |snap_words_a_total - st_clear_ack| mod 65536 */
extern volatile uint32_t g_sample_claim_diff;     /* |snap_b_claim - st_clear_claim| mod 65536 */

/* Waits and timeouts (master). */
extern volatile uint32_t g_sample_to_a;         /* VALID_A wait timeouts */
extern volatile uint32_t g_sample_to_b;         /* VALID_B wait timeouts */
extern volatile uint32_t g_sample_maxw_a;       /* longest VALID_A wait, ms */
extern volatile uint32_t g_sample_maxw_b;       /* longest VALID_B wait, ms */
extern volatile uint32_t g_sample_phase;        /* current test phase (1..3) */
extern volatile uint32_t g_sample_halted;       /* 1 after a timeout halt */

extern volatile uint16_t g_sample_last[8];      /* ring of the latest A words */
extern volatile uint32_t g_sample_last_pos;

#endif
