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

/* Master-side A direction (reply blocks received). */
extern volatile uint32_t g_sample_blk_a;        /* reply blocks completed */
extern volatile uint32_t g_sample_words_a;      /* reply words verified */
extern volatile uint32_t g_sample_ng_a;         /* reply word mismatches */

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
