/* Bus communication architecture evaluation sample (RA8P: bus master).
 * See sample_bus.h. */

#include "sample_bus.h"

#include "hal_data.h"

volatile uint32_t g_sample_sector_count = 0U;
volatile uint32_t g_sample_irq_count    = 0U;

volatile uint32_t g_sample_blk_a        = 0U;
volatile uint32_t g_sample_words_a      = 0U;
volatile uint32_t g_sample_words_a_total = 0U;
volatile uint32_t g_sample_ng_a         = 0U;

volatile uint32_t g_sample_blk_b        = 0U;
volatile uint32_t g_sample_words_b      = 0U;

volatile uint32_t g_sample_st_blk_b     = 0U;
volatile uint32_t g_sample_st_words_b   = 0U;
volatile uint32_t g_sample_st_ng_b      = 0U;
volatile uint32_t g_sample_st_anom      = 0U;
volatile uint32_t g_sample_st_to        = 0U;

volatile uint32_t g_sample_fifo_a_max     = 0U;
volatile uint32_t g_sample_fifo_b_max     = 0U;
volatile uint32_t g_sample_st_fifo_a_max  = 0U;
volatile uint32_t g_sample_st_fifo_b_max  = 0U;

volatile uint32_t g_sample_b_claim        = 0U;
volatile uint32_t g_sample_b_yield        = 0U;
volatile uint32_t g_sample_b_defer = 0U;
volatile uint32_t g_sample_final = 0U;
volatile uint32_t g_sample_b_blk_diff = 0U;
volatile uint32_t g_sample_b_word_diff = 0U;
volatile uint32_t g_sample_st_ring_over   = 0U;
volatile uint32_t g_sample_st_offer_abort = 0U;

volatile uint32_t g_sample_st_clear_ack   = 0U;
volatile uint32_t g_sample_st_clear_claim = 0U;
volatile uint32_t g_sample_ack_diff       = 0U;
volatile uint32_t g_sample_claim_diff     = 0U;

volatile uint32_t g_sample_to_a         = 0U;
volatile uint32_t g_sample_to_b         = 0U;
volatile uint32_t g_sample_maxw_a       = 0U;
volatile uint32_t g_sample_maxw_b       = 0U;
volatile uint32_t g_sample_phase        = 1U;
volatile uint32_t g_sample_halted       = 0U;

volatile uint16_t g_sample_last[8];
volatile uint32_t g_sample_last_pos     = 0U;

/* IRQ0 callback (interrupt context): sector notification, one-way.
 * Count only; no response is made. */
void sample_irq0_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
    g_sample_sector_count++;
}

/* IRQ2 callback (interrupt context): reply block start notification.
 * Count only; the master thread runs the block transfer. */
void sample_irq_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
    g_sample_irq_count++;
}
