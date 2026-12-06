#include "bus_reader_thread.h"
#include "b2_observe.h"
#include "sample_bus.h"
#include "hal_data.h"

/* Bus communication architecture evaluation sample (RA8P: bus master).
 * Claim revision (claim-r1, on top of the fifo-r1 FIFOs): the bus
 * drive right for the B direction is claimed by the master itself,
 * under the change specification of 2026-12-01.
 *
 *   A direction: the bus read step pushes each word it reads into
 *   the A receive FIFO; a separate verify step pops words from the
 *   FIFO and runs the block verification (sequence continuity, word
 *   patterns, status decode). The verify step runs while the bus
 *   step waits (inside the VALID waits and the IRQ2 wait), so
 *   verification never sits between an RD cycle and its CLEAR.
 *   B direction: the phase logic composes a whole B block into the
 *   B transmit FIFO first; the send step drains the FIFO between
 *   A blocks, under a bus claim (below).
 *
 * Bus claim for B: B transfers happen only between A blocks, at
 * the master's own timing. Before driving anything, the master
 * holds CLEAR Low as the claim level and checks VALID_A once:
 * if VALID_A is High the slave is starting (or serving) an offer,
 * so the claim is released and A takes precedence; if it is Low,
 * the master drives the B block and releases the claim (CLEAR
 * High) when the block is done. The slave raises VALID_A before
 * it drives and checks CLEAR after raising it, so the two orders
 * interlock: at most one side drives the data lines. There is no
 * mid-block insertion from claim-r1 (the change specification
 * section 4.4: questions are placed in the gaps between reply
 * blocks, as in the production traffic shape).
 *
 * A FIFO that is full back-pressures its producer through the
 * existing VALID/IRQ flow (the master drains the verify step inline
 * rather than dropping a word; the slave holds its offered word
 * until CLEAR). Nothing is overwritten or dropped silently. Each
 * FIFO's maximum occupancy is recorded and reported.
 *
 * This thread is the only bus user on the master side: every RD/WR
 * cycle is issued here, so bus cycles never overlap.
 *
 * A direction (slave -> master), per block:
 *   IRQ2 (block start, once) -> for each word: wait VALID_A ->
 *   RD read -> push to the A FIFO -> CLEAR pulse (the master's
 *   active clear, P-24) -> slave advances to the next word.
 *   The read step frames the block from the header word (tag and
 *   length only); content verification belongs to the verify step.
 * B direction (master -> slave), per block:
 *   for each word in the B FIFO: wait VALID_B (slave ready) ->
 *   drive word -> WR pulse -> release the data pins. The slave
 *   latches the word on the WR edge by its own interrupt.
 *
 * On a VALID wait timeout the thread records it and halts the test
 * flow (the report keeps running). It never advances silently.
 *
 * Pins are configured at runtime (GPIO), so the sample does not
 * depend on the project's stored pin configuration. IRQ0/IRQ2 pins
 * are set as input + IRQ enable (ISEL routing to the ICU).
 * VALID lines are asserted High; IRQ2/IRQ0/CLEAR are active Low.
 */

/* Data pin order D0..D15 (AP-RA8P-0A, same pins the SDRAM DQ lines use). */
static const bsp_io_port_pin_t s_data_pin[16] =
{
    BSP_IO_PORT_03_PIN_02,    /* D0  = P302 */
    BSP_IO_PORT_03_PIN_01,    /* D1  = P301 */
    BSP_IO_PORT_03_PIN_00,    /* D2  = P300 */
    BSP_IO_PORT_01_PIN_12,    /* D3  = P112 */
    BSP_IO_PORT_01_PIN_13,    /* D4  = P113 */
    BSP_IO_PORT_01_PIN_14,    /* D5  = P114 */
    BSP_IO_PORT_01_PIN_15,    /* D6  = P115 */
    BSP_IO_PORT_06_PIN_09,    /* D7  = P609 */
    BSP_IO_PORT_10_PIN_11,    /* D8  = PA11 */
    BSP_IO_PORT_10_PIN_12,    /* D9  = PA12 */
    BSP_IO_PORT_10_PIN_13,    /* D10 = PA13 */
    BSP_IO_PORT_10_PIN_14,    /* D11 = PA14 */
    BSP_IO_PORT_06_PIN_10,    /* D12 = P610 */
    BSP_IO_PORT_06_PIN_11,    /* D13 = P611 */
    BSP_IO_PORT_06_PIN_12,    /* D14 = P612 */
    BSP_IO_PORT_06_PIN_13     /* D15 = P613 */
};

#define SAMPLE_RD_PIN      BSP_IO_PORT_10_PIN_07    /* RD = PA07 (CN1.47) */
#define SAMPLE_WR_PIN      BSP_IO_PORT_06_PIN_14    /* WR = P614 (CN1.43) */
#define SAMPLE_CLEAR_PIN   BSP_IO_PORT_01_PIN_01    /* CLEAR = P101 (CN3.23) */
#define SAMPLE_VALIDA_PIN  BSP_IO_PORT_01_PIN_02    /* VALID_A = P102 (CN3.22) */
#define SAMPLE_VALIDB_PIN  BSP_IO_PORT_01_PIN_03    /* VALID_B = P103 (CN3.21) */
#define SAMPLE_MON1_PIN    BSP_IO_PORT_03_PIN_03    /* MON1 = P303 */

#define SAMPLE_WAIT_TIMEOUT_MS    (500U)
#define SAMPLE_PHASE2_START_MS    (60000U)
#define SAMPLE_PHASE3_START_MS    (150000U)

#define SAMPLE_FIFO_LEN    (32U)

/* Word FIFO with monotonic head/tail counters (single producer,
 * single consumer, both in this thread; the split is logical). */
typedef struct
{
    uint16_t buf[SAMPLE_FIFO_LEN];
    uint32_t head;    /* next write position (monotonic) */
    uint32_t tail;    /* next read position (monotonic) */
    uint32_t max;     /* maximum occupancy seen */
} word_fifo_t;

static word_fifo_t s_fifo_a;    /* A receive FIFO: read step -> verify step */
static word_fifo_t s_fifo_b;    /* B transmit FIFO: phase logic -> send step */

/* Pending B block lengths, in FIFO order (the send step counts a
 * block complete when it has sent this many words). */
static uint32_t s_b_len_q[4];
static uint32_t s_b_len_head = 0U;
static uint32_t s_b_len_tail = 0U;

static uint32_t fifo_count(word_fifo_t * p_fifo)
{
    return p_fifo->head - p_fifo->tail;
}

static void fifo_push(word_fifo_t * p_fifo, uint16_t word)
{
    uint32_t count;

    /* The caller guarantees room (see the push sites). */
    p_fifo->buf[p_fifo->head % SAMPLE_FIFO_LEN] = word;
    p_fifo->head++;
    count = fifo_count(p_fifo);
    if (count > p_fifo->max)
    {
        p_fifo->max = count;
    }
}

static uint32_t fifo_pop(word_fifo_t * p_fifo, uint16_t * p_word)
{
    if (0U == fifo_count(p_fifo))
    {
        return 0U;
    }
    *p_word = p_fifo->buf[p_fifo->tail % SAMPLE_FIFO_LEN];
    p_fifo->tail++;
    return 1U;
}

static uint16_t fifo_peek(word_fifo_t * p_fifo)
{
    return p_fifo->buf[p_fifo->tail % SAMPLE_FIFO_LEN];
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

static uint16_t read_word(void)
{
    uint16_t word = 0U;
    uint32_t i;
    bsp_io_level_t level;

    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_RD_PIN, BSP_IO_LEVEL_LOW);
    R_BSP_SoftwareDelay(2U, BSP_DELAY_UNITS_MICROSECONDS);
    for (i = 0U; i < 16U; i++)
    {
        level = BSP_IO_LEVEL_LOW;
        (void) R_IOPORT_PinRead(&g_ioport_ctrl, s_data_pin[i], &level);
        if (BSP_IO_LEVEL_HIGH == level)
        {
            word = (uint16_t) (word | (uint16_t) (1U << i));
        }
    }
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_RD_PIN, BSP_IO_LEVEL_HIGH);

    return word;
}

/* ---- Verify step (consumer of the A receive FIFO) ---- */

static uint32_t s_v_in_block = 0U;
static uint32_t s_v_tag      = 0U;
static uint32_t s_v_seq      = 0U;
static uint32_t s_v_len      = 0U;
static uint32_t s_v_idx      = 0U;
static uint32_t s_v_expect   = 0U;    /* next expected A block sequence */
static uint16_t s_v_words[16];        /* current block, for the status decode */
static uint32_t s_v_mon1_div = 0U;
static bsp_io_level_t s_v_mon1 = BSP_IO_LEVEL_LOW;

/* Pop and verify every word currently in the A receive FIFO. Runs
 * while the bus step waits, so it adds no bus-cycle delay. */
static void verify_consume(void)
{
    uint16_t word;

    while (fifo_pop(&s_fifo_a, &word))
    {
        if (!s_v_in_block)
        {
            s_v_tag = ((uint32_t) word >> 14) & 3U;
            s_v_seq = ((uint32_t) word >> 7) & 0x7FU;
            s_v_len = (uint32_t) word & 0x7FU;
            if (((SAMPLE_TAG_REPLY != s_v_tag) && (SAMPLE_TAG_STATUS != s_v_tag)) ||
                (0U == s_v_len) || (s_v_len > 16U))
            {
                /* The read step already counted this framing error
                 * and halted the flow; drop the word without
                 * entering a block. */
                continue;
            }
            if (s_v_seq != s_v_expect)
            {
                g_sample_ng_a++;    /* a block was lost or duplicated */
            }
            s_v_expect = (s_v_seq + 1U) & 0x7FU;
            s_v_words[0] = word;
            s_v_idx      = 1U;
            s_v_in_block = 1U;
        }
        else
        {
            if (s_v_idx < 16U)
            {
                s_v_words[s_v_idx] = word;
            }
            if (SAMPLE_TAG_STATUS != s_v_tag)
            {
                if (word != sample_word(s_v_tag, s_v_seq, s_v_idx))
                {
                    g_sample_ng_a++;
                }
                s_v_mon1_div++;
                if (s_v_mon1_div >= 16U)
                {
                    s_v_mon1_div = 0U;
                    s_v_mon1 = (BSP_IO_LEVEL_LOW == s_v_mon1) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
                    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, s_v_mon1);
                }
            }
            s_v_idx++;
        }

        if (s_v_in_block && (s_v_idx >= s_v_len))
        {
            s_v_in_block = 0U;
            if (SAMPLE_TAG_STATUS == s_v_tag)
            {
                /* Status block payload: slave counters, 16-bit each.
                 * Words 7 and 8 (present from fifo-r1) carry the
                 * slave's FIFO maximum occupancies; words 9 and 10
                 * (from claim-r1, status block is 11 words) carry
                 * the ring overrun count and the offer abort
                 * count. */
                if (s_v_len >= 7U)
                {
                    g_sample_st_blk_b   = s_v_words[1];
                    g_sample_st_words_b = s_v_words[2];
                    g_sample_st_ng_b    = s_v_words[3];
                    g_sample_st_anom    = s_v_words[4];
                    g_sample_st_to      = s_v_words[5];
                }
                if (s_v_len >= 9U)
                {
                    g_sample_st_fifo_a_max = s_v_words[7];
                    g_sample_st_fifo_b_max = s_v_words[8];
                }
                if (s_v_len >= 10U)
                {
                    g_sample_st_ring_over = s_v_words[9];
                }
                if (s_v_len >= 11U)
                {
                    g_sample_st_offer_abort = s_v_words[10];
                }
            }
            else
            {
                g_sample_blk_a++;
                g_sample_words_a += s_v_len;
            }
        }
    }
}

/* Wait until the given VALID pin is High. Returns 1 on success and
 * records the wait; returns 0 on timeout. The verify step runs
 * during the wait. */
static uint32_t wait_valid(bsp_io_port_pin_t pin, volatile uint32_t * p_max_wait)
{
    uint32_t waited = 0U;
    bsp_io_level_t level = BSP_IO_LEVEL_LOW;

    while (waited < SAMPLE_WAIT_TIMEOUT_MS)
    {
        verify_consume();
        (void) R_IOPORT_PinRead(&g_ioport_ctrl, pin, &level);
        if (BSP_IO_LEVEL_HIGH == level)
        {
            if (waited > *p_max_wait)
            {
                *p_max_wait = waited;
            }
            return 1U;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
        waited++;
    }
    return 0U;
}

static void pulse_clear(void)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_LOW);
    vTaskDelay(pdMS_TO_TICKS(5U));
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
    /* Settle: the slave advances on the CLEAR edge; give it time to
     * set the next word before the next read. */
    vTaskDelay(pdMS_TO_TICKS(2U));
}

/* Compose one B block into the B transmit FIFO. */
static void enqueue_b_block(uint32_t tag, uint32_t len, uint32_t seq)
{
    uint32_t idx;

    for (idx = 0U; idx < len; idx++)
    {
        fifo_push(&s_fifo_b, sample_word(tag, seq, (0U == idx) ? len : idx));
    }
    g_sample_fifo_b_max = s_fifo_b.max;
    s_b_len_q[s_b_len_head % 4U] = len;
    s_b_len_head++;
}

/* Drain the B transmit FIFO. Returns 0 on a VALID_B wait timeout. */
static uint32_t send_fifo_b(void)
{
    while (0U != fifo_count(&s_fifo_b))
    {
        uint16_t word = fifo_peek(&s_fifo_b);

        if (!wait_valid(SAMPLE_VALIDB_PIN, &g_sample_maxw_b))
        {
            g_sample_to_b++;
            return 0U;
        }
        data_pins_output();
        drive_word(word);
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_WR_PIN, BSP_IO_LEVEL_LOW);
        R_BSP_SoftwareDelay(100U, BSP_DELAY_UNITS_MICROSECONDS);
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_WR_PIN, BSP_IO_LEVEL_HIGH);
        R_BSP_SoftwareDelay(100U, BSP_DELAY_UNITS_MICROSECONDS);
        data_pins_input();
        (void) fifo_pop(&s_fifo_b, &word);
        g_sample_words_b++;

        /* A pending block is complete when its words are all sent. */
        if (s_b_len_tail != s_b_len_head)
        {
            static uint32_t s_b_sent_in_block = 0U;
            s_b_sent_in_block++;
            if (s_b_sent_in_block >= s_b_len_q[s_b_len_tail % 4U])
            {
                s_b_sent_in_block = 0U;
                s_b_len_tail++;
                g_sample_blk_b++;
            }
        }
    }
    return 1U;
}

/* Claim the bus for a B transfer (change specification 4.1).
 * Holds CLEAR Low as the claim level and checks VALID_A once:
 * returns 1 with the claim held when VALID_A is Low (the slave is
 * not driving and, seeing CLEAR Low, will not start); returns 0
 * with the claim released when VALID_A is High (the slave is
 * starting or serving an offer: A takes precedence and the caller
 * retries the B transfer after that A block). The claim does not
 * wait; the interlock is in the two check orders (the slave raises
 * VALID_A before driving and checks CLEAR after raising it). */
static uint32_t claim_bus(void)
{
    bsp_io_level_t level = BSP_IO_LEVEL_HIGH;

    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_LOW);
    g_sample_b_claim++;
    (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, &level);
    if (BSP_IO_LEVEL_HIGH == level)
    {
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
        return 0U;
    }
    return 1U;
}

static void release_bus(void)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
}

/* Drain the B transmit FIFO under a bus claim. Returns 1 when the
 * FIFO was drained, 0 when the claim yielded to an A offer (the
 * FIFO keeps its words and no halt is set). A send timeout inside
 * releases the claim and sets the halt, as before. */
static uint32_t send_fifo_b_claimed(void)
{
    if (!claim_bus())
    {
        return 0U;
    }
    if (!send_fifo_b())
    {
        release_bus();
        g_sample_halted = 1U;
        return 0U;
    }
    release_bus();
    return 1U;
}

/* Push one read word into the A receive FIFO, making room by
 * running the verify step if the FIFO is full. */
static void push_a_word(uint16_t word)
{
    while (fifo_count(&s_fifo_a) >= SAMPLE_FIFO_LEN)
    {
        verify_consume();
    }
    fifo_push(&s_fifo_a, word);
    g_sample_fifo_a_max = s_fifo_a.max;
    g_sample_last[g_sample_last_pos] = word;
    g_sample_last_pos = (g_sample_last_pos + 1U) % 8U;
}

/* bus_reader entry function (sample: bus master) */
/* pvParameters contains TaskHandle_t */
void bus_reader_thread_entry(void * pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    uint32_t irq2_seen = 0U;
    uint32_t b_seq     = 0U;
    uint32_t b_alt     = 0U;    /* B kind alternation between blocks */
    TickType_t start_tick;

    b2_start_blink(0U, 1U, 2U);

    data_pins_input();
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_RD_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_RD_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_WR_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_WR_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, IOPORT_CFG_PORT_DIRECTION_INPUT);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, IOPORT_CFG_PORT_DIRECTION_INPUT);
    /* IRQ2 input (P100) and IRQ0 input (P400): runtime setting. */
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, BSP_IO_PORT_01_PIN_00,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, BSP_IO_PORT_04_PIN_00,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);

    if ((FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_external_irq0_ctrl, &g_external_irq0_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_external_irq0_ctrl)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_external_irq2_ctrl, &g_external_irq2_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_external_irq2_ctrl)))
    {
        g_sample_halted = 2U;    /* initialization failure: do not run the bus */
    }

    start_tick = xTaskGetTickCount();

    while (1)
    {
        uint32_t elapsed_ms;
        uint16_t header;
        uint32_t tag;
        uint32_t len;
        uint32_t idx;

        if (g_sample_halted)
        {
            vTaskDelay(pdMS_TO_TICKS(100U));
            continue;
        }

        elapsed_ms = (uint32_t) ((xTaskGetTickCount() - start_tick) * portTICK_PERIOD_MS);
        g_sample_phase = (elapsed_ms < SAMPLE_PHASE2_START_MS) ? 1U :
                         ((elapsed_ms < SAMPLE_PHASE3_START_MS) ? 2U : 3U);

        if (irq2_seen >= g_sample_irq_count)
        {
            verify_consume();
            vTaskDelay(pdMS_TO_TICKS(1U));
            continue;
        }
        irq2_seen++;

        /* Header word: read, push to the A FIFO, and frame the
         * block (tag and length only; the verify step checks the
         * content). */
        if (!wait_valid(SAMPLE_VALIDA_PIN, &g_sample_maxw_a))
        {
            g_sample_to_a++;
            g_sample_halted = 1U;
            continue;
        }
        header = read_word();
        push_a_word(header);
        pulse_clear();

        tag = ((uint32_t) header >> 14) & 3U;
        len = (uint32_t) header & 0x7FU;
        if (((SAMPLE_TAG_REPLY != tag) && (SAMPLE_TAG_STATUS != tag)) ||
            (0U == len) || (len > 16U))
        {
            g_sample_ng_a++;
            g_sample_halted = 1U;    /* header is not in the evaluation data design */
            continue;
        }

        for (idx = 1U; idx < len; idx++)
        {
            if (!wait_valid(SAMPLE_VALIDA_PIN, &g_sample_maxw_a))
            {
                g_sample_to_a++;
                g_sample_halted = 1U;
                break;
            }
            push_a_word(read_word());
            pulse_clear();
        }
        if (g_sample_halted)
        {
            continue;
        }

        if (SAMPLE_TAG_STATUS == tag)
        {
            continue;    /* status blocks carry no B scheduling */
        }

        /* Phases 2-3: B blocks go out between reply blocks only,
         * under a bus claim (claim-r1; no mid-block insertion).
         * At most one B block is composed ahead: if the FIFO
         * still holds a block whose claim yielded to an A offer,
         * that block goes first and no new block is composed.
         * Phase 2 alternates question (2 words) and parameter
         * (4 words); phase 3 cycles 2 / 4 / 16 words (long/short
         * mix). Reply blocks are always 7 words. */
        if (g_sample_phase >= 2U)
        {
            if (0U == fifo_count(&s_fifo_b))
            {
                uint32_t b_tag;
                uint32_t b_len;
                if (3U == g_sample_phase)
                {
                    uint32_t rot = b_alt % 3U;
                    b_tag = (0U == rot) ? SAMPLE_TAG_QUESTION : SAMPLE_TAG_PARAM;
                    b_len = (0U == rot) ? 2U : ((1U == rot) ? 4U : 16U);
                    b_alt++;
                }
                else
                {
                    b_tag = (0U == b_alt) ? SAMPLE_TAG_QUESTION : SAMPLE_TAG_PARAM;
                    b_len = (0U == b_alt) ? 2U : 4U;
                    b_alt ^= 1U;
                }
                enqueue_b_block(b_tag, b_len, b_seq);
                b_seq = (b_seq + 1U) & 0x7FU;
            }
            (void) send_fifo_b_claimed();
        }
    }
}
