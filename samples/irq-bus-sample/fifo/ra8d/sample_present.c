/* Bus communication architecture evaluation sample (RA8D: FPGA-side
 * slave). See the design document for the evaluated scheme.
 *
 * FIFO revision (fifo-r1): both directions are staged through FIFOs
 * on this side too, mirroring the master side, so a delay on either
 * side is absorbed by the FIFO depth instead of stalling the other
 * side at once.
 *
 * A direction (slave -> master), block transfer:
 *   each block is composed into the A transmit FIFO as soon as the
 *   previous block has been fully taken, so composition (including
 *   the status snapshot) overlaps the offer gap and never sits
 *   between a CLEAR and the next word. Service of a queued block
 *   starts at its due time: drive the head word, set VALID_A,
 *   assert IRQ2 once for the block. Each CLEAR pops one word from
 *   the FIFO (VALID_A drops while the word changes, then rises
 *   again). IRQ2 is released at the first CLEAR of the block.
 * B direction (master -> slave), block transfer:
 *   the master drives each word and pulses WR; the WR interrupt
 *   latches the word into the B receive FIFO (ring buffer). VALID_B
 *   tells the master the ring has room. A consume step in the main
 *   loop assembles and verifies the blocks.
 * The maximum occupancy of each FIFO is recorded; the two maxima
 * travel to the master in the status block (words 7 and 8, so the
 * status block is 9 words from fifo-r1; reply blocks stay 7 words).
 * IRQ0 (sector) pulses every 2 s, independent of the data flow.
 * Every 10th A block is a status block carrying this side's
 * counters to the master.
 *
 * Monitor LEDs (AP-RA8D-0A board manual section 2.5.1: MON1 =
 * P809, MON2 = P813, High = lit): MON1 toggles every 16 words the
 * master has taken (same cadence as the master's MON1, so both
 * boards blink together while data flows); MON2 is lit while this
 * slave runs and stays off when the initialisation failed.
 *
 * Word encoding (evaluation data design, shared with the master):
 *   header (idx 0): bits 15-14 tag, bits 13-7 block sequence,
 *                   bits 6-0 block length
 *   data  (idx>=1): bits 15-14 tag, bits 13-7 block sequence,
 *                   bits 6-0 word index
 *   tag: 0 status, 1 reply, 2 question, 3 parameter.
 *   Status payload words carry counter values instead (16-bit
 *   each): 1 B blocks, 2 B words, 3 B mismatches, 4 anomalies,
 *   5 timeouts, 6 CLEAR count, 7 A FIFO maximum occupancy,
 *   8 B FIFO (ring) maximum occupancy.
 *
 * All bus pins are configured at runtime as GPIO. The data pins are
 * driven only while a word is offered (VALID_A set); otherwise they
 * are inputs.
 */

#include "sample_present.h"

#include "hal_data.h"
#include "FreeRTOS.h"
#include "task.h"

/* Data pin order D0..D15 (AP-RA8D-0A). */
static const bsp_io_port_pin_t s_data_pin[16] =
{
    BSP_IO_PORT_06_PIN_01,    /* D0  = P601 */
    BSP_IO_PORT_06_PIN_02,    /* D1  = P602 */
    BSP_IO_PORT_06_PIN_03,    /* D2  = P603 */
    BSP_IO_PORT_06_PIN_04,    /* D3  = P604 */
    BSP_IO_PORT_06_PIN_05,    /* D4  = P605 */
    BSP_IO_PORT_06_PIN_06,    /* D5  = P606 */
    BSP_IO_PORT_06_PIN_07,    /* D6  = P607 */
    BSP_IO_PORT_10_PIN_00,    /* D7  = PA00 */
    BSP_IO_PORT_06_PIN_09,    /* D8  = P609 */
    BSP_IO_PORT_06_PIN_10,    /* D9  = P610 */
    BSP_IO_PORT_06_PIN_11,    /* D10 = P611 */
    BSP_IO_PORT_06_PIN_12,    /* D11 = P612 */
    BSP_IO_PORT_06_PIN_13,    /* D12 = P613 */
    BSP_IO_PORT_06_PIN_14,    /* D13 = P614 */
    BSP_IO_PORT_06_PIN_15,    /* D14 = P615 */
    BSP_IO_PORT_10_PIN_08     /* D15 = PA08 */
};

#define SAMPLE_NOTIFY_PIN    BSP_IO_PORT_05_PIN_09    /* P509 (CN2.18): IRQ2 to the master */
#define SAMPLE_SECTOR_PIN    BSP_IO_PORT_02_PIN_06    /* P206 (CN2.35): IRQ0 to the master */
#define SAMPLE_CLEAR_PIN     BSP_IO_PORT_05_PIN_10    /* P510 (CN2.17): CLEAR from the master (IRQ3) */
#define SAMPLE_VALIDA_PIN    BSP_IO_PORT_05_PIN_06    /* P506 (CN2.20): VALID_A to the master */
#define SAMPLE_VALIDB_PIN    BSP_IO_PORT_05_PIN_05    /* P505 (CN2.21): VALID_B to the master */
#define SAMPLE_WR_PIN        BSP_IO_PORT_10_PIN_10    /* PA10 (CN1.41): WR from the master (IRQ4) */
#define SAMPLE_MON1_PIN      BSP_IO_PORT_08_PIN_09    /* P809: MON1 (board manual 2.5.1) */
#define SAMPLE_MON2_PIN      BSP_IO_PORT_08_PIN_13    /* P813: MON2 (board manual 2.5.1) */

#define SAMPLE_RING_LEN      (32U)
#define SAMPLE_TXFIFO_LEN    (32U)

static uint16_t sample_word(uint32_t tag, uint32_t seq, uint32_t idx_or_len)
{
    return (uint16_t) (((tag & 3U) << 14) | ((seq & 0x7FU) << 7) | (idx_or_len & 0x7FU));
}

/* Interrupt-side state. */
static volatile uint32_t s_clear_count = 0U;
static volatile uint16_t s_ring[SAMPLE_RING_LEN];
static volatile uint32_t s_ring_head   = 0U;    /* written by the WR callback */

/* A transmit FIFO (main loop only): composed blocks wait here
 * until they are served. Monotonic head/tail counters. */
static uint16_t s_txfifo[SAMPLE_TXFIFO_LEN];
static uint32_t s_tx_head = 0U;
static uint32_t s_tx_tail = 0U;
static uint32_t s_tx_max  = 0U;    /* maximum occupancy (one block length) */

/* B receive FIFO maximum occupancy. */
static uint32_t s_ring_max = 0U;

/* Slave counters (reported to the master in status blocks). */
volatile uint32_t g_sample_sl_blk_b      = 0U;
volatile uint32_t g_sample_sl_words_b    = 0U;
volatile uint32_t g_sample_sl_ng_b       = 0U;
volatile uint32_t g_sample_sl_anom       = 0U;
volatile uint32_t g_sample_sl_to         = 0U;
volatile uint32_t g_sample_sl_init_fault = 0U;

void sample_clear_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
    s_clear_count++;
}

void sample_wr_callback(external_irq_callback_args_t * p_args)
{
    uint16_t word = 0U;
    uint32_t i;
    bsp_io_level_t level;
    uint32_t next;

    FSP_PARAMETER_NOT_USED(p_args);
    for (i = 0U; i < 16U; i++)
    {
        level = BSP_IO_LEVEL_LOW;
        (void) R_IOPORT_PinRead(&g_ioport_ctrl, s_data_pin[i], &level);
        if (BSP_IO_LEVEL_HIGH == level)
        {
            word = (uint16_t) (word | (uint16_t) (1U << i));
        }
    }
    next = (s_ring_head + 1U) % SAMPLE_RING_LEN;
    s_ring[s_ring_head] = word;
    s_ring_head = next;
}

static void data_pins_input(void)
{
    uint32_t i;
    for (i = 0U; i < 16U; i++)
    {
        (void) R_IOPORT_PinCfg(&g_ioport_ctrl, s_data_pin[i], IOPORT_CFG_PORT_DIRECTION_INPUT);
    }
}

static void data_pins_output(void)
{
    uint32_t i;
    for (i = 0U; i < 16U; i++)
    {
        (void) R_IOPORT_PinCfg(&g_ioport_ctrl, s_data_pin[i], IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    }
}

static void drive_word(uint16_t word)
{
    uint32_t i;
    for (i = 0U; i < 16U; i++)
    {
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, s_data_pin[i],
                                 (0U != (word & (uint16_t) (1U << i))) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW);
    }
}

static uint32_t tx_count(void)
{
    return s_tx_head - s_tx_tail;
}

static void tx_push(uint16_t word)
{
    s_txfifo[s_tx_head % SAMPLE_TXFIFO_LEN] = word;
    s_tx_head++;
    if (tx_count() > s_tx_max)
    {
        s_tx_max = tx_count();
    }
}

static uint16_t tx_peek(void)
{
    return s_txfifo[s_tx_tail % SAMPLE_TXFIFO_LEN];
}

static void tx_pop(void)
{
    s_tx_tail++;
}

void sample_present_run(void)
{
    TickType_t start_tick;
    TickType_t next_sector;
    TickType_t next_due;

    /* A supply state. blk_no / blk_seq name the block being
     * composed; svc_* name the block being served. */
    uint32_t blk_tag    = 1U;
    uint32_t blk_seq    = 0U;
    uint32_t blk_len    = 7U;
    uint32_t blk_no     = 0U;
    uint32_t queued_len = 0U;    /* length of the block waiting in the FIFO */
    uint32_t serving    = 0U;
    uint32_t svc_len    = 0U;
    uint32_t svc_idx    = 0U;
    uint32_t clear_seen = 0U;
    TickType_t offer_tick = 0;
    uint32_t to_counted = 0U;

    /* Monitor LED state. */
    uint32_t mon1_div = 0U;
    bsp_io_level_t mon1 = BSP_IO_LEVEL_LOW;

    /* B consumption state. */
    uint32_t ring_tail  = 0U;
    uint32_t b_in_block = 0U;
    uint32_t b_tag      = 0U;
    uint32_t b_seq      = 0U;
    uint32_t b_need     = 0U;
    uint32_t b_got      = 0U;

    data_pins_input();
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_NOTIFY_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_NOTIFY_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_SECTOR_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_SECTOR_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, BSP_IO_LEVEL_LOW);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_CLEAR_PIN,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_WR_PIN,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_MON1_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, BSP_IO_LEVEL_LOW);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_MON2_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON2_PIN, BSP_IO_LEVEL_LOW);

    if ((FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_ext_irq_clear_ctrl, &g_ext_irq_clear_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_ext_irq_clear_ctrl)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_ext_irq_wr_ctrl, &g_ext_irq_wr_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_ext_irq_wr_ctrl)))
    {
        g_sample_sl_init_fault = 1U;
    }
    if (!g_sample_sl_init_fault)
    {
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON2_PIN, BSP_IO_LEVEL_HIGH);
    }

    start_tick  = xTaskGetTickCount();
    next_sector = start_tick + pdMS_TO_TICKS(2000U);
    next_due    = start_tick + pdMS_TO_TICKS(500U);

    for ( ; ; )
    {
        TickType_t now = xTaskGetTickCount();

        /* Sector notification (IRQ0): every 2 s, independent. */
        if ((int32_t) (now - next_sector) >= 0)
        {
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_SECTOR_PIN, BSP_IO_LEVEL_LOW);
            vTaskDelay(pdMS_TO_TICKS(5U));
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_SECTOR_PIN, BSP_IO_LEVEL_HIGH);
            next_sector += pdMS_TO_TICKS(2000U);
            now = xTaskGetTickCount();
        }

        /* A: compose the next block into the transmit FIFO as soon
         * as the FIFO is empty and no block is being served. The
         * status payload is a snapshot taken here, at composition
         * time. Service of the block waits for next_due below. */
        if (!serving && (0U == tx_count()) && !g_sample_sl_init_fault)
        {
            uint32_t i;

            if (9U == (blk_no % 10U))
            {
                blk_tag = 0U;    /* status block: 9 words from fifo-r1 */
                blk_len = 9U;
            }
            else
            {
                blk_tag = 1U;    /* reply block: always 7 words */
                blk_len = 7U;
            }
            tx_push(sample_word(blk_tag, blk_seq, blk_len));
            if (0U == blk_tag)
            {
                uint32_t payload[8];
                payload[0] = g_sample_sl_blk_b;
                payload[1] = g_sample_sl_words_b;
                payload[2] = g_sample_sl_ng_b;
                payload[3] = g_sample_sl_anom;
                payload[4] = g_sample_sl_to;
                payload[5] = s_clear_count;
                payload[6] = s_tx_max;
                payload[7] = s_ring_max;
                for (i = 0U; i < 8U; i++)
                {
                    tx_push((uint16_t) (payload[i] & 0xFFFFU));
                }
            }
            else
            {
                for (i = 1U; i < blk_len; i++)
                {
                    tx_push(sample_word(blk_tag, blk_seq, i));
                }
            }
            queued_len = blk_len;
        }

        /* A: start serving a queued block when its due time comes. */
        if (!serving && (0U != tx_count()) && ((int32_t) (now - next_due) >= 0))
        {
            data_pins_output();
            drive_word(tx_peek());
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, BSP_IO_LEVEL_HIGH);
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_NOTIFY_PIN, BSP_IO_LEVEL_LOW);
            serving    = 1U;
            svc_len    = queued_len;
            svc_idx    = 0U;
            offer_tick = now;
            to_counted = 0U;
        }

        /* A: CLEAR events pop words from the transmit FIFO. */
        while (clear_seen < s_clear_count)
        {
            clear_seen++;
            if (!serving)
            {
                g_sample_sl_anom++;    /* CLEAR with no word offered */
                continue;
            }
            tx_pop();
            mon1_div++;
            if (mon1_div >= 16U)
            {
                mon1_div = 0U;
                mon1 = (BSP_IO_LEVEL_LOW == mon1) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, mon1);
            }
            if (0U == svc_idx)
            {
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_NOTIFY_PIN, BSP_IO_LEVEL_HIGH);
            }
            if (svc_idx >= (svc_len - 1U))
            {
                /* Block complete. */
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, BSP_IO_LEVEL_LOW);
                data_pins_input();
                serving = 0U;
                blk_no++;
                blk_seq = (blk_seq + 1U) & 0x7FU;
                next_due = now + pdMS_TO_TICKS(50U);
            }
            else
            {
                svc_idx++;
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, BSP_IO_LEVEL_LOW);
                R_BSP_SoftwareDelay(200U, BSP_DELAY_UNITS_MICROSECONDS);
                drive_word(tx_peek());
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, BSP_IO_LEVEL_HIGH);
            }
        }

        /* A: offer timeout (record once per block, keep holding). */
        if (serving && !to_counted &&
            ((uint32_t) ((now - offer_tick) * portTICK_PERIOD_MS) > 2000U))
        {
            g_sample_sl_to++;
            to_counted = 1U;
        }

        /* B: consume latched words into blocks. */
        while (ring_tail != s_ring_head)
        {
            uint16_t word = s_ring[ring_tail];
            ring_tail = (ring_tail + 1U) % SAMPLE_RING_LEN;
            if (!b_in_block)
            {
                uint32_t tag = ((uint32_t) word >> 14) & 3U;
                uint32_t len = (uint32_t) word & 0x7FU;
                if (((2U == tag) || (3U == tag)) && (len >= 2U) && (len <= 16U))
                {
                    b_in_block = 1U;
                    b_tag  = tag;
                    b_seq  = ((uint32_t) word >> 7) & 0x7FU;
                    b_need = len;
                    b_got  = 1U;
                }
                else
                {
                    g_sample_sl_ng_b++;
                }
            }
            else
            {
                if (word != sample_word(b_tag, b_seq, b_got))
                {
                    g_sample_sl_ng_b++;
                }
                b_got++;
                if (b_got >= b_need)
                {
                    b_in_block = 0U;
                    g_sample_sl_blk_b++;
                    g_sample_sl_words_b += b_need;
                }
            }
        }

        /* B: VALID_B follows the ring occupancy; record its max. */
        {
            uint32_t occupancy = (s_ring_head + SAMPLE_RING_LEN - ring_tail) % SAMPLE_RING_LEN;
            if (occupancy > s_ring_max)
            {
                s_ring_max = occupancy;
            }
            if (occupancy >= 24U)
            {
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, BSP_IO_LEVEL_LOW);
            }
            else if (occupancy <= 16U)
            {
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, BSP_IO_LEVEL_HIGH);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}
