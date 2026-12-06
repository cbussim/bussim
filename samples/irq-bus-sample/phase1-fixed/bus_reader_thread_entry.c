#include "bus_reader_thread.h"
#include "b2_observe.h"
#include "sample_bus.h"
#include "hal_data.h"

/* Bus communication architecture evaluation sample (RA8P: bus master).
 *
 * This thread is the only bus user on the master side: every RD/WR
 * cycle is issued here, so bus cycles never overlap. The logical
 * requests of the two directions are independent: a B block
 * (question/parameter, master -> slave) can be inserted between
 * blocks and, in phase 2, in the middle of an A block; the slave
 * keeps the A block's state (VALID + current word) during the
 * insertion.
 *
 * A direction (slave -> master), per block:
 *   IRQ2 (block start, once) -> for each word: wait VALID_A ->
 *   RD read -> verify -> CLEAR pulse (the master's active clear,
 *   P-24) -> slave advances to the next word.
 * B direction (master -> slave), per block:
 *   for each word: wait VALID_B (slave ready) -> drive word ->
 *   WR pulse -> release the data pins. The slave latches the word
 *   on the WR edge by its own interrupt.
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
#define SAMPLE_PHASE2_START_MS    (0xFFFFFFFFU)    /* phase-1 fixed build: boundary disabled */
#define SAMPLE_PHASE3_START_MS    (0xFFFFFFFFU)    /* phase-1 fixed build: boundary disabled */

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

/* Wait until the given VALID pin is High. Returns 1 on success and
 * records the wait; returns 0 on timeout. */
static uint32_t wait_valid(bsp_io_port_pin_t pin, volatile uint32_t * p_max_wait)
{
    uint32_t waited = 0U;
    bsp_io_level_t level = BSP_IO_LEVEL_LOW;

    while (waited < SAMPLE_WAIT_TIMEOUT_MS)
    {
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

/* Send one B block (question or parameter). Returns 0 on timeout. */
static uint32_t send_b_block(uint32_t tag, uint32_t len, uint32_t seq)
{
    uint32_t idx;

    for (idx = 0U; idx < len; idx++)
    {
        uint16_t word = sample_word(tag, seq, (0U == idx) ? len : idx);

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
        g_sample_words_b++;
    }
    g_sample_blk_b++;
    return 1U;
}

/* bus_reader entry function (sample: bus master) */
/* pvParameters contains TaskHandle_t */
void bus_reader_thread_entry(void * pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    uint32_t irq2_seen = 0U;
    uint32_t expected_a_seq = 0U;    /* A block sequence continuity (reply and status share it) */
    uint32_t b_seq     = 0U;
    uint32_t b_alt     = 0U;    /* B kind alternation between blocks */
    uint32_t mon1_div  = 0U;
    bsp_io_level_t mon1 = BSP_IO_LEVEL_LOW;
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
        uint16_t block_words[16];
        uint32_t tag;
        uint32_t seq;
        uint32_t len;
        uint32_t idx;
        uint32_t inserted;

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
            vTaskDelay(pdMS_TO_TICKS(1U));
            continue;
        }
        irq2_seen++;

        /* Header word. */
        if (!wait_valid(SAMPLE_VALIDA_PIN, &g_sample_maxw_a))
        {
            g_sample_to_a++;
            g_sample_halted = 1U;
            continue;
        }
        block_words[0] = read_word();
        g_sample_last[g_sample_last_pos] = block_words[0];
        g_sample_last_pos = (g_sample_last_pos + 1U) % 8U;
        pulse_clear();

        tag = ((uint32_t) block_words[0] >> 14) & 3U;
        seq = ((uint32_t) block_words[0] >> 7) & 0x7FU;
        len = (uint32_t) block_words[0] & 0x7FU;
        if (((SAMPLE_TAG_REPLY != tag) && (SAMPLE_TAG_STATUS != tag)) ||
            (0U == len) || (len > 16U))
        {
            g_sample_ng_a++;
            g_sample_halted = 1U;    /* header is not in the evaluation data design */
            continue;
        }

        if (seq != expected_a_seq)
        {
            g_sample_ng_a++;    /* a block was lost or duplicated */
        }
        expected_a_seq = (seq + 1U) & 0x7FU;

        inserted = 0U;
        for (idx = 1U; idx < len; idx++)
        {
            /* Phase 2: insert a question block in the middle of a
             * reply block (after 4 words have been read). */
            if ((2U == g_sample_phase) && (SAMPLE_TAG_REPLY == tag) &&
                (4U == idx) && !inserted)
            {
                inserted = 1U;
                if (!send_b_block(SAMPLE_TAG_QUESTION, 2U, b_seq))
                {
                    g_sample_halted = 1U;
                    break;
                }
                b_seq = (b_seq + 1U) & 0x7FU;
            }

            if (!wait_valid(SAMPLE_VALIDA_PIN, &g_sample_maxw_a))
            {
                g_sample_to_a++;
                g_sample_halted = 1U;
                break;
            }
            block_words[idx] = read_word();
            g_sample_last[g_sample_last_pos] = block_words[idx];
            g_sample_last_pos = (g_sample_last_pos + 1U) % 8U;
            pulse_clear();

            if (SAMPLE_TAG_STATUS == tag)
            {
                continue;    /* status words are decoded after the block */
            }
            if (block_words[idx] != sample_word(tag, seq, idx))
            {
                g_sample_ng_a++;
            }
            mon1_div++;
            if (mon1_div >= 16U)
            {
                mon1_div = 0U;
                mon1 = (BSP_IO_LEVEL_LOW == mon1) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, mon1);
            }
        }
        if (g_sample_halted)
        {
            continue;
        }

        if (SAMPLE_TAG_STATUS == tag)
        {
            /* Status block payload: slave counters, 16-bit each. */
            if (len >= 7U)
            {
                g_sample_st_blk_b   = block_words[1];
                g_sample_st_words_b = block_words[2];
                g_sample_st_ng_b    = block_words[3];
                g_sample_st_anom    = block_words[4];
                g_sample_st_to      = block_words[5];
            }
            continue;
        }

        g_sample_blk_a++;
        g_sample_words_a += len;

        /* Phases 2-3: one B block between reply blocks. Phase 2
         * alternates question (2 words) and parameter (4 words);
         * phase 3 cycles 2 / 4 / 16 words (long/short mix). Reply
         * blocks are always 7 words. */
        if (g_sample_phase >= 2U)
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
            if (!send_b_block(b_tag, b_len, b_seq))
            {
                g_sample_halted = 1U;
                continue;
            }
            b_seq = (b_seq + 1U) & 0x7FU;
        }
    }
}
