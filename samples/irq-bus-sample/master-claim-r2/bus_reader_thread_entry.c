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
 *   step waits (inside the word waits), so verification never
 *   sits between a word notification and its acknowledge.
 *   B direction: the phase logic composes a whole B block into the
 *   B transmit FIFO first; the send step drains the FIFO between
 *   A blocks, under a bus claim (below).
 *
 * Claim-r2 (2026-12-02): two behaviours are aligned to the
 * intended sequence diagrams. The VALID_B wait in the B send step
 * is flow control, not a timeout: the slave lowers VALID_B while
 * its receive ring is nearly full and raises it when room
 * returns, so the send step pauses and resumes (UC7) instead of
 * halting after 500 ms. And B scheduling follows every A block,
 * status blocks included (UC4: the retry comes after the next
 * A block, of either kind).
 *
 * Claim-r3 (2026-12-03): the UC7 flow-control wait gains a
 * bounded stop guard (SAMPLE_FLOW_STOP_GUARD_MS): if VALID_B
 * stays Low beyond the guard, the wait counts a VALID_B timeout
 * and the drain fails, so the claim is released and the flow
 * halts instead of waiting without bound (change specification
 * sections 3/5). The bus claim itself is now taken by a
 * pre-read plus critical section: VALID_A is read before CLEAR
 * is touched, and re-checked inside the critical section, so a
 * claim that yields to an A offer never drives CLEAR Low at
 * all (and is not counted). The status block is 12 words; its
 * CLEAR ack count (word 6) and claim count (word 11) are
 * decoded and collated separately against this side's totals,
 * mod 65536, at the block's snapshot boundary.
 *
 * Signal-role separation (2026-12-03, Claude fix set, replacing
 * the claim-r3 arbitration): one signal no longer carries two
 * meanings. CLEAR is written only by the master and carries
 * only its bus request for B; A word acknowledges are WR pulses
 * issued while the slave owns the bus; IRQ2 falls once per A
 * word; VALID_A stays High for a whole A block. A claim is:
 * request (drive CLEAR Low), then grant only if VALID_A reads
 * inactive; the data pins are driven only after a grant, and a
 * claim that is not granted is withdrawn without touching data.
 * The collation boundary is the end of the A block just before
 * a status block. At a halt the step only drains; the end-of-run
 * B collation is taken at the second status block after B
 * generation stops (SAMPLE_B_STOP_MS) and the B FIFO empties.
 *
 * Bus claim for B: B transfers happen only between A blocks, at
 * the master's own timing, under the claim rule above (request,
 * then grant on VALID_A inactive). There is no mid-block
 * insertion from claim-r1 (the change specification section 4.4:
 * questions are placed in the gaps between reply blocks, as in
 * the production traffic shape).
 *
 * A FIFO that is full back-pressures its producer through the
 * existing VALID/IRQ flow (the master drains the verify step inline
 * rather than dropping a word; the slave holds its offered word
 * until the WR acknowledge). Nothing is overwritten or dropped
 * silently. Each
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
#define SAMPLE_FLOW_STOP_GUARD_MS (2000U)    /* UC7 stop guard for VALID_B flow wait */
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

/* Collation boundary tracking and the end-of-run collation state.
 * The boundary is the end of the A block just before a status
 * block: the slave snapshots its ack / claim counts there, and
 * this side pairs them with its word total before the status
 * block's own words are added and with the claim count saved at
 * that same block end. */
static uint32_t s_clm_at_block_end = 0U; /* b_claim when the last A block was fully read (bus step) */
static uint32_t s_clm_boundary = 0U;     /* the value that pairs with the current status block */
static uint32_t s_b_quiet = 0U;          /* B generation stopped and the B FIFO is empty */
static uint32_t s_quiet_status = 0U;     /* status blocks started since s_b_quiet */
static uint32_t s_finalized = 0U;        /* halt drain done */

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
            /* Collation boundary: the end of the A block just
             * before this status block. The slave's words 6 and
             * 11 are its ack / claim counts snapshotted there;
             * the matching master-side values are the word total
             * BEFORE this block is added, and the claim count
             * saved by the bus step at that same block end. */
            uint32_t snap_w_before = g_sample_words_a_total & 0xFFFFU;
            uint32_t snap_claim_prev = s_clm_boundary & 0xFFFFU;

            s_v_in_block = 0U;

            if (SAMPLE_TAG_STATUS == s_v_tag)
            {
                /* Status block payload: slave counters, 16-bit each.
                 * Words 7 and 8 (present from fifo-r1) carry the
                 * slave's FIFO maximum occupancies; words 9 and 10
                 * (from claim-r1, status block is 11 words) carry
                 * the ring overrun count and the offer abort
                 * count; word 11 (from claim-r3, status block is
                 * 12 words) carries the slave's CLEAR claim count,
                 * and word 6 is its CLEAR ack count. The two CLEAR
                 * counts are collated separately at the CR-02
                 * boundary defined above, mod 65536. */
                if (s_v_len >= 7U)
                {
                    g_sample_st_blk_b   = s_v_words[1];
                    g_sample_st_words_b = s_v_words[2];
                    g_sample_st_ng_b    = s_v_words[3];
                    g_sample_st_anom    = s_v_words[4];
                    g_sample_st_to      = s_v_words[5];
                    g_sample_st_clear_ack = s_v_words[6];

                    uint32_t ack_e = (snap_w_before - g_sample_st_clear_ack) & 0xFFFFU;
                    g_sample_ack_diff = (ack_e <= 0x8000U) ? ack_e : (0x10000U - ack_e);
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
                if (s_v_len >= 12U)
                {
                    g_sample_st_clear_claim = s_v_words[11];

                    uint32_t clm_e = (snap_claim_prev - g_sample_st_clear_claim) & 0xFFFFU;
                    g_sample_claim_diff = (clm_e <= 0x8000U) ? clm_e : (0x10000U - clm_e);
                }

                /* End-of-run collation of the B direction. The second status
                 * block started after B went quiet is composed after the slave
                 * has consumed its ring. */
                if ((s_quiet_status >= 2U) && (0U == g_sample_final) && (s_v_len >= 7U))
                {
                    g_sample_b_blk_diff = (g_sample_blk_b - g_sample_st_blk_b) & 0xFFFFU;
                    g_sample_b_word_diff = (g_sample_words_b - g_sample_st_words_b) & 0xFFFFU;
                    g_sample_final = 1U;
                }
            }
            else
            {
                g_sample_blk_a++;
                g_sample_words_a += s_v_len;
            }

            g_sample_words_a_total += s_v_len;
        }
    }
}

/* Halt: stop driving, release CLEAR and drain the A receive FIFO.
 * dAck / dClm keep the value of the last status boundary: totals at
 * the halt have no slave snapshot taken at the same point. */
static void finalize_and_verify_at_halt(void)
{
    data_pins_input();
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
    verify_consume();
}

/* A word acknowledge: one WR pulse while this side does not own the
 * bus (data pins are inputs). CLEAR is never used for acknowledge. */
static void pulse_ack(void)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_WR_PIN, BSP_IO_LEVEL_LOW);
    R_BSP_SoftwareDelay(100U, BSP_DELAY_UNITS_MICROSECONDS);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_WR_PIN, BSP_IO_LEVEL_HIGH);
    R_BSP_SoftwareDelay(100U, BSP_DELAY_UNITS_MICROSECONDS);
}

/* Wait for the next word notification (one IRQ2 edge per A word).
 * VALID_A must be High with it: the slave owns the bus for the whole
 * block. Returns 0 on timeout or on a notification without ownership. */
static uint32_t wait_word(uint32_t words_seen)
{
    TickType_t start = xTaskGetTickCount();
    bsp_io_level_t level = BSP_IO_LEVEL_LOW;

    while (g_sample_irq_count <= words_seen)
    {
        verify_consume();
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(SAMPLE_WAIT_TIMEOUT_MS))
        {
            return 0U;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
    uint32_t waited = (uint32_t) ((xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
    if (waited > g_sample_maxw_a)
    {
        g_sample_maxw_a = waited;
    }
    (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, &level);
    return (BSP_IO_LEVEL_HIGH == level) ? 1U : 0U;
}

/* After the last acknowledge of a block, wait until the slave has
 * released the bus (VALID_A Low) or has already notified the next
 * block. A state wait, not a fixed delay. */
static uint32_t wait_block_released(uint32_t words_seen)
{
    TickType_t start = xTaskGetTickCount();
    bsp_io_level_t level = BSP_IO_LEVEL_HIGH;

    for ( ; ; )
    {
        (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, &level);
        if ((BSP_IO_LEVEL_LOW == level) || (g_sample_irq_count > words_seen))
        {
            return 1U;
        }
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(SAMPLE_WAIT_TIMEOUT_MS))
        {
            return 0U;
        }
        verify_consume();
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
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

/* UC7 (claim-r3; CR-04): flow-control wait on VALID_B with a
 * bounded stop guard measured in real elapsed time (tick
 * difference; the limit stays SAMPLE_FLOW_STOP_GUARD_MS).
 * Drains verify_consume() while waiting; if VALID_B stays Low
 * beyond the guard (or external halt is requested), counts
 * to_b and returns 0 so the caller releases CLEAR High and
 * halts cleanly. */
static uint32_t wait_valid_b_flow(volatile uint32_t * p_max_wait)
{
    TickType_t start_tick = xTaskGetTickCount();
    TickType_t guard_ticks = pdMS_TO_TICKS(SAMPLE_FLOW_STOP_GUARD_MS);
    bsp_io_level_t level = BSP_IO_LEVEL_LOW;

    for ( ; ; )
    {
        TickType_t elapsed_ticks;
        uint32_t elapsed_ms;

        if (g_sample_halted)
        {
            return 0U;
        }

        verify_consume();

        (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDB_PIN, &level);
        elapsed_ticks = xTaskGetTickCount() - start_tick;
        elapsed_ms = (uint32_t) (elapsed_ticks * portTICK_PERIOD_MS);

        if (BSP_IO_LEVEL_HIGH == level)
        {
            if (elapsed_ms > *p_max_wait)
            {
                *p_max_wait = elapsed_ms;
            }
            return 1U;
        }

        if (elapsed_ticks >= guard_ticks)
        {
            if (elapsed_ms > *p_max_wait)
            {
                *p_max_wait = elapsed_ms;
            }
            g_sample_to_b++;
            return 0U;
        }

        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}

/* Drain the B transmit FIFO. Returns 0 when the UC7 stop guard
 * stops the drain (the unsent words stay in the FIFO). */
static uint32_t send_fifo_b(void)
{
    while (0U != fifo_count(&s_fifo_b))
    {
        uint16_t word = fifo_peek(&s_fifo_b);

        if (!wait_valid_b_flow(&g_sample_maxw_b))
        {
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

/* Bus claim for B. Flag ownership: CLEAR is written only by the
 * master, VALID_A only by the slave. Request = drive the own flag;
 * grant = then read the other flag inactive. Data pins are driven only
 * after a grant. CLEAR carries nothing but this request.
 * bDef: gave up before requesting (no CLEAR edge).
 * bClm: requests (CLEAR falling edges). bYld: requests withdrawn.
 * Grants = bClm - bYld. */
static uint32_t claim_bus(void)
{
    bsp_io_level_t level = BSP_IO_LEVEL_HIGH;
    uint32_t claimed = 0U;

    (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, &level);
    if (BSP_IO_LEVEL_HIGH == level)
    {
        g_sample_b_defer++;
        return 0U;
    }

    taskENTER_CRITICAL();
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_LOW);
    __DSB();
    g_sample_b_claim++;
    (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, &level); /* own flag is on the pin */
    (void) R_IOPORT_PinRead(&g_ioport_ctrl, SAMPLE_VALIDA_PIN, &level);
    if (BSP_IO_LEVEL_LOW == level)
    {
        claimed = 1U;
    }
    else
    {
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
        g_sample_b_yield++;
    }
    taskEXIT_CRITICAL();

    return claimed;
}

static void release_bus(void)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_CLEAR_PIN, BSP_IO_LEVEL_HIGH);
}

/* Drain the B transmit FIFO under a bus claim. Returns 1 when the
 * FIFO was drained, 0 when the claim yielded to an A offer (the
 * FIFO keeps its words and no halt is set). From claim-r3 the
 * drain can also stop on the UC7 guard: the claim is released
 * and the flow halts (the unsent words stay in the FIFO). */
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
            if (0U == s_finalized)
            {
                s_finalized = 1U;
                finalize_and_verify_at_halt();
            }
            vTaskDelay(pdMS_TO_TICKS(100U));
            continue;
        }

        elapsed_ms = (uint32_t) ((xTaskGetTickCount() - start_tick) * portTICK_PERIOD_MS);
        g_sample_phase = (elapsed_ms < SAMPLE_PHASE2_START_MS) ? 1U :
                         ((elapsed_ms < SAMPLE_PHASE3_START_MS) ? 2U : 3U);

        /* irq2_seen now counts A words (one IRQ2 edge per word). */
        if (irq2_seen >= g_sample_irq_count)
        {
            verify_consume();
            vTaskDelay(pdMS_TO_TICKS(1U));
            continue;
        }

        if (!wait_word(irq2_seen))
        {
            g_sample_to_a++;
            g_sample_halted = 1U;
            continue;
        }
        header = read_word();
        irq2_seen++;
        tag = ((uint32_t) header >> 14) & 3U;
        len = (uint32_t) header & 0x7FU;
        if (SAMPLE_TAG_STATUS == tag)
        {
            s_clm_boundary = s_clm_at_block_end; /* saved at the previous block end */
            if (s_b_quiet)
            {
                s_quiet_status++;
            }
        }
        push_a_word(header);
        pulse_ack();

        if (((SAMPLE_TAG_REPLY != tag) && (SAMPLE_TAG_STATUS != tag)) ||
            (0U == len) || (len > 16U))
        {
            g_sample_ng_a++;
            g_sample_halted = 1U; /* header is not in the evaluation data design */
            continue;
        }

        for (idx = 1U; idx < len; idx++)
        {
            if (!wait_word(irq2_seen))
            {
                g_sample_to_a++;
                g_sample_halted = 1U;
                break;
            }
            push_a_word(read_word());
            irq2_seen++;
            pulse_ack();
        }
        if (g_sample_halted)
        {
            continue;
        }

        /* Observation boundary: every claim issued before this point
         * belongs to this block end; the gap claim below does not. */
        s_clm_at_block_end = g_sample_b_claim;

        if (!wait_block_released(irq2_seen))
        {
            g_sample_to_a++;
            g_sample_halted = 1U;
            continue;
        }

        if (g_sample_phase >= 2U)
        {
            if ((0U == fifo_count(&s_fifo_b)) && (elapsed_ms < SAMPLE_B_STOP_MS))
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
            if (0U != fifo_count(&s_fifo_b))
            {
                (void) send_fifo_b_claimed();
            }
            else if (elapsed_ms >= SAMPLE_B_STOP_MS)
            {
                s_b_quiet = 1U;
            }
        }
    }
}
