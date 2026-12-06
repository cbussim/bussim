/* sem_sample.h - Bus drive-right exclusion (semaphore) evaluation sample.
 *
 * Purpose
 *   Verify, on the real two-board bench, that the right to drive the
 *   shared 16-bit data bus can be passed between the two boards by
 *   signal-line state alone, so that the two sides never drive the
 *   data lines at the same time. This is the exclusion mechanism
 *   only: fixed-pattern words are exchanged and checked, nothing else
 *   is carried. Packet meanings, the three-phase transfer structure
 *   of the interrupt bus sample, and the IRQ0/IRQ2 evaluation are not
 *   part of this sample.
 *
 * Boards and roles
 *   RA8D (SEM_D = 1) is the slave side, RA8P (SEM_D = 0) is the
 *   master side. The two sides face each other over the bus; the
 *   mechanism exists only as a pair.
 *
 * The excluded object
 *   The right to drive the shared data lines D0-D15. At any moment at
 *   most one side has its data pins configured as outputs. The grant
 *   and its return are expressed with the control lines:
 *     A direction (RA8D -> RA8P): the slave drives a word and raises
 *       VALID_A. The master reads the word, then pulls CLEAR low.
 *       The slave releases the bus (data pins back to inputs), drops
 *       VALID_A, and the master returns CLEAR high. Four phases, all
 *       confirmed by line state; no fixed-time handover is used.
 *     B direction (RA8P -> RA8D): the slave raises VALID_B as a
 *       grant. The master either returns the grant unused (CLEAR low
 *       pulse, an "empty return") or drives a word and pulls WR low.
 *       The slave reads the word, drops VALID_B as the receive
 *       acknowledgement, and the master releases the bus and returns
 *       WR high. The slave issues no next grant until WR is high.
 *   The control lines themselves have fixed directions and are not
 *   the excluded object. The interrupt lines are not used; the whole
 *   exchange is level-synchronized.
 *
 * Data and checking
 *   Words are a fixed pattern: pattern(n, salt) for the n-th word of
 *   each direction (16-bit wrap). Both sides count the exchanges, so
 *   both expect the same word at the same time. A mismatch is counted
 *   in sem_ng and stops the sample as a fault: on this bench a wrong
 *   word is treated as a broken exchange, not as noise to step over.
 *   Every fourth B grant is returned empty, so the empty-return path
 *   is exercised continuously.
 *
 * Fault behaviour
 *   Any wait that exceeds its timeout, any line state the protocol
 *   does not allow, and any data mismatch stop the sample:
 *   sem_fault records the stage number, the data pins go back to
 *   inputs, MON2 goes off, and MON1 blinks the stage number in a
 *   repeating group. There is no silent resynchronisation; recovery
 *   is a power cycle of both boards.
 *
 * Startup waits
 *   The first waits on both sides use the longer startup timeout
 *   (SEM_START_WAIT_MS): the slave waits for the master's idle
 *   levels, and also for the first CLEAR after its first offer
 *   (the master's readiness is inferred from static levels, so the
 *   first acknowledgement gets the same margin); the master waits
 *   that long for the first offer. Once the first exchange has
 *   moved, every wait uses the running timeout (SEM_WAIT_MS).
 *
 * Drive check
 *   Immediately after driving a word, the driving side reads the
 *   bus back and compares it with the word it drove. A difference
 *   means the other side is driving too (or the wiring is wrong)
 *   and is treated as a fault. This makes "never drive at the same
 *   time" something the board itself checks on every word, not only
 *   a property of the sequence.
 *
 * Indicators (both boards)
 *   MON1: progress. Toggles once every 16 completed A exchanges.
 *         On a fault it blinks the fault stage (see above).
 *   MON2: running. Lit once initialisation has completed, off on a
 *         fault. (The RA8P report thread may blink MON2 during its
 *         startup sequence; after that this sample owns it.)
 *   RA8P also reports its counters to the PC by UDP every 5 s
 *   (SEM-REPORT, see b3_report.c).
 *
 * Counters (globals, one set per board)
 *   sem_a     A-direction exchanges completed.
 *   sem_b     B-direction payload exchanges completed.
 *   sem_empty B grants returned empty.
 *   sem_ng    Pattern mismatches seen (the sample stops at the
 *             first one, so this is 0 or 1 in practice).
 *   sem_fault 0 while running; the stage number after a fault stop.
 *
 * Provenance
 *   The mechanism was first drafted by ChatGPT as "handover r1"
 *   (GitHub Issue #1, comment 7282840487, 2026-12-01) and built
 *   unchanged on both boards. This file is that draft finished into
 *   an evaluable sample by Muse: formatting and comments, the
 *   MON1/MON2 indication, the UDP report, a longer startup wait, and
 *   the mismatch-stops-the-sample rule above. A second revision
 *   applied the Gemini and Claude reviews of 2026-12-01: the first
 *   waits on both sides now use the startup timeout symmetrically,
 *   and every driven word is read back and checked.
 *
 * Usage
 *   Include this header in exactly one translation unit per board,
 *   with SEM_D defined as 1 (RA8D) or 0 (RA8P) before the include.
 *
 * Combined variant (sem-hc-sample)
 *   This copy of the header is the one used when the semaphore
 *   sample runs together with the 100 us health-check sample.
 *   Two differences, both in the including entries:
 *     - SEM_CLEAR is predefined by the entries as P712 on both
 *       boards. In the combined wiring the P101/P510 line carries
 *       STC instead (the health check keeps its own dedicated
 *       lines, exactly as in its standalone sample), so CLEAR
 *       moves to one added wire: RA8P CN2.29 (P712) to
 *       RA8D CN2.50 (P712).
 *     - SEM_COMBINED is defined, so the slave leaves P509 and
 *       P206 alone (P509 is the health check's ANS output).
 *   The state machine is unchanged from the standalone r3.
 */

#ifndef SEM_SAMPLE_H
#define SEM_SAMPLE_H

#include "hal_data.h"
#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>
#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Pin maps                                                            */
/* ------------------------------------------------------------------ */

/* Compose an FSP pin value from a port number and a pin number. */
#define SEM_PIN(port, num) ((bsp_io_port_pin_t) (((port) << 8) | (num)))

#if SEM_D
/* RA8D (slave). Data: D0-D6 = P601-P607, D7 = PA00,
 * D8-D14 = P609-P615, D15 = PA08. */
static const bsp_io_port_pin_t sem_data_pin[16] =
{
    SEM_PIN(6, 1),  SEM_PIN(6, 2),  SEM_PIN(6, 3),  SEM_PIN(6, 4),
    SEM_PIN(6, 5),  SEM_PIN(6, 6),  SEM_PIN(6, 7),  SEM_PIN(10, 0),
    SEM_PIN(6, 9),  SEM_PIN(6, 10), SEM_PIN(6, 11), SEM_PIN(6, 12),
    SEM_PIN(6, 13), SEM_PIN(6, 14), SEM_PIN(6, 15), SEM_PIN(10, 8)
};
#define SEM_VALID_A  SEM_PIN(5, 6)   /* P506, output: A word offered   */
#define SEM_VALID_B  SEM_PIN(5, 5)   /* P505, output: B grant / B ack  */
#ifndef SEM_CLEAR
#define SEM_CLEAR    SEM_PIN(5, 10)  /* P510, input:  A ack / B return */
#endif
#define SEM_WR       SEM_PIN(10, 10) /* PA10, input:  B word strobe    */
#define SEM_NOTIFY   SEM_PIN(5, 9)   /* P509, output: unused, idle High */
#define SEM_SECTOR   SEM_PIN(2, 6)   /* P206, output: unused, idle High */
#define SEM_MON1     SEM_PIN(8, 9)   /* P809 */
#define SEM_MON2     SEM_PIN(8, 13)  /* P813 */
#else
/* RA8P (master). Data: D0 = P302, D1 = P301, D2 = P300,
 * D3-D6 = P112-P115, D7 = P609, D8-D11 = PA11-PA14,
 * D12-D15 = P610-P613. */
static const bsp_io_port_pin_t sem_data_pin[16] =
{
    SEM_PIN(3, 2),  SEM_PIN(3, 1),  SEM_PIN(3, 0),  SEM_PIN(1, 12),
    SEM_PIN(1, 13), SEM_PIN(1, 14), SEM_PIN(1, 15), SEM_PIN(6, 9),
    SEM_PIN(10, 11), SEM_PIN(10, 12), SEM_PIN(10, 13), SEM_PIN(10, 14),
    SEM_PIN(6, 10), SEM_PIN(6, 11), SEM_PIN(6, 12), SEM_PIN(6, 13)
};
#define SEM_VALID_A  SEM_PIN(1, 2)   /* P102, input:  A word offered   */
#define SEM_VALID_B  SEM_PIN(1, 3)   /* P103, input:  B grant / B ack  */
#ifndef SEM_CLEAR
#define SEM_CLEAR    SEM_PIN(1, 1)   /* P101, output: A ack / B return */
#endif
#define SEM_WR       SEM_PIN(6, 14)  /* P614, output: B word strobe    */
#define SEM_RD       SEM_PIN(10, 7)  /* PA07, output: A read strobe    */
#define SEM_MON1     SEM_PIN(3, 3)   /* P303 */
#define SEM_MON2     SEM_PIN(3, 8)   /* P308 */
#endif

/* ------------------------------------------------------------------ */
/* Counters and constants                                              */
/* ------------------------------------------------------------------ */

volatile uint32_t sem_a;      /* A exchanges completed                */
volatile uint32_t sem_b;      /* B payload exchanges completed        */
volatile uint32_t sem_empty;  /* B grants returned empty              */
volatile uint32_t sem_ng;     /* Pattern mismatches (stops sample)    */
volatile uint32_t sem_fault;  /* 0 = running, else the fault stage    */
volatile uint16_t sem_last;     /* The word seen at the latest check  */
volatile uint16_t sem_expected; /* The pattern expected at that check.
                                 * After a data fault the two hold the
                                 * mismatching pair, so a stopped sample
                                 * still says what was read. (Recording
                                 * shape adopted from ChatGPT's late
                                 * version of this sample.) */

#define SEM_SALT_A        (0xA55AU)  /* Pattern salt, A direction     */
#define SEM_SALT_B        (0x5AA5U)  /* Pattern salt, B direction     */
#define SEM_WAIT_MS       (2000U)    /* Running waits: timeout        */
#define SEM_START_WAIT_MS (10000U)   /* Startup waits: the other board
                                      * may come up a few seconds later */

/* Stage numbers recorded in sem_fault. 1 = initialisation,
 * 2 = waiting for an offer / idle check, 3 = A exchange,
 * 4 = B grant, 5 = B payload transfer. */

/* ------------------------------------------------------------------ */
/* Small GPIO helpers. Each returns false when the FSP call fails,     */
/* which the caller treats as a fault.                                 */
/* ------------------------------------------------------------------ */

static bool sem_cfg(bsp_io_port_pin_t pin, uint32_t cfg)
{
    return (FSP_SUCCESS == R_IOPORT_PinCfg(&g_ioport_ctrl, pin, cfg));
}

static bool sem_put(bsp_io_port_pin_t pin, bool high)
{
    return (FSP_SUCCESS == R_IOPORT_PinWrite(&g_ioport_ctrl, pin,
                                             high ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW));
}

static bool sem_get(bsp_io_port_pin_t pin, bool * p_high)
{
    bsp_io_level_t level;

    if (FSP_SUCCESS != R_IOPORT_PinRead(&g_ioport_ctrl, pin, &level))
    {
        return false;
    }
    *p_high = (BSP_IO_LEVEL_HIGH == level);
    return true;
}

static bool sem_input(bsp_io_port_pin_t pin)
{
    return sem_cfg(pin, IOPORT_CFG_PORT_DIRECTION_INPUT);
}

static bool sem_output(bsp_io_port_pin_t pin, bool high)
{
    return sem_cfg(pin, IOPORT_CFG_PORT_DIRECTION_OUTPUT |
                        (high ? IOPORT_CFG_PORT_OUTPUT_HIGH : IOPORT_CFG_PORT_OUTPUT_LOW));
}

/* Release the data bus: every data pin back to an input. */
static bool sem_hiz(void)
{
    bool ok = true;

    for (unsigned i = 0U; i < 16U; i++)
    {
        if (!sem_input(sem_data_pin[i]))
        {
            ok = false;
        }
    }
    return ok;
}

/* Drive one word onto the data bus. The caller must hold the drive
 * right (see the file header) before calling this. */
static bool sem_drive(uint16_t word)
{
    for (unsigned i = 0U; i < 16U; i++)
    {
        if (!sem_output(sem_data_pin[i], (0U != ((word >> i) & 1U))))
        {
            return false;
        }
    }
    return true;
}

/* Read the word currently on the data bus (pins are inputs). */
static bool sem_read_data(uint16_t * p_word)
{
    *p_word = 0U;
    for (unsigned i = 0U; i < 16U; i++)
    {
        bool high;

        if (!sem_get(sem_data_pin[i], &high))
        {
            return false;
        }
        if (high)
        {
            *p_word = (uint16_t) (*p_word | (uint16_t) (1U << i));
        }
    }
    return true;
}

/* Drive one word and immediately read the bus back. Returns false
 * when the read-back differs from the driven word, which means the
 * other side is driving at the same time (or the wiring is wrong). */
static bool sem_drive_checked(uint16_t word)
{
    uint16_t read_back;

    if (!sem_drive(word))
    {
        return false;
    }
    if (!sem_read_data(&read_back))
    {
        return false;
    }
    if (read_back != word)
    {
        sem_last     = read_back;
        sem_expected = word;
        return false;
    }
    return true;
}

/* Wait until a pin reaches the wanted level, polling once per tick.
 * Returns false on timeout or on a read failure. */
static bool sem_wait_pin(bsp_io_port_pin_t pin, bool want_high, uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();

    for ( ; ; )
    {
        bool high;

        if (!sem_get(pin, &high))
        {
            return false;
        }
        if (high == want_high)
        {
            return true;
        }
        if ((TickType_t) (xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms))
        {
            return false;
        }
        vTaskDelay(1U);
    }
}

/* The fixed check pattern: the n-th word of a direction. */
static uint16_t sem_pattern(uint32_t n, uint16_t salt)
{
    return (uint16_t) ((uint16_t) (n * 40503U) ^ salt);
}

/* ------------------------------------------------------------------ */
/* Indicators and the fault stop                                       */
/* ------------------------------------------------------------------ */

static bool sem_mon1_state;

/* Toggle MON1; called when an A exchange completes. */
static void sem_progress(void)
{
    if (0U == (sem_a & 15U))
    {
        sem_mon1_state = !sem_mon1_state;
        (void) sem_put(SEM_MON1, sem_mon1_state);
    }
}

/* Stop the sample at the given stage and show it on the board:
 * data pins released, MON2 off, MON1 blinking the stage number in
 * a repeating group (0.4 s on / 0.4 s off, then 2 s dark). */
static void sem_fail(uint32_t stage)
{
    sem_fault = stage;
    (void) sem_hiz();
    (void) sem_put(SEM_MON2, false);

    for ( ; ; )
    {
        for (uint32_t i = 0U; i < stage; i++)
        {
            (void) sem_put(SEM_MON1, true);
            vTaskDelay(pdMS_TO_TICKS(400U));
            (void) sem_put(SEM_MON1, false);
            vTaskDelay(pdMS_TO_TICKS(400U));
        }
        vTaskDelay(pdMS_TO_TICKS(2000U));
    }
}

/* ------------------------------------------------------------------ */
/* The exchange loop. One iteration moves one A word and offers one    */
/* B grant. This function never returns; a fault ends in sem_fail().   */
/* ------------------------------------------------------------------ */

static void sem_run(void)
{
    uint32_t stage = 1U;
#if SEM_D
    bool     first_wait = true;  /* Slave: the first CLEAR wait uses
                                  * the startup timeout. */
    bool     c_high;   /* Slave only: CLEAR / WR levels. */
    bool     w_high;
#else
    bool     a_high;   /* Master only: VALID_A / VALID_B levels. */
    bool     b_high;
    uint32_t offer_wait_ms = SEM_START_WAIT_MS;  /* Master: the first
                                  * offer wait uses the startup timeout. */
#endif
    uint16_t data;

    /* --- Initial state: bus released, indicators off. --- */
    if (!sem_hiz() ||
        !sem_output(SEM_MON1, false) ||
        !sem_output(SEM_MON2, false))
    {
        sem_fail(1U);
    }
    sem_mon1_state = false;

#if SEM_D
    /* Slave: VALID_A / VALID_B are outputs starting low (nothing
     * offered, no grant). CLEAR and WR are inputs. The notification
     * and sector lines of the bus sample are not used here; they are
     * held at their idle level. In the combined build (SEM_COMBINED)
     * they are left to the health-check part instead: P509 is its
     * ANS output there. */
    if (!sem_output(SEM_VALID_A, false) ||
        !sem_output(SEM_VALID_B, false) ||
        !sem_input(SEM_CLEAR) ||
        !sem_input(SEM_WR))
    {
        sem_fail(1U);
    }
#ifndef SEM_COMBINED
    if (!sem_output(SEM_NOTIFY, true) ||
        !sem_output(SEM_SECTOR, true))
    {
        sem_fail(1U);
    }
#endif

    /* The master's idle state is CLEAR high and WR high. The master
     * may come up a few seconds after this board, so the startup
     * wait is longer than the running waits. */
    if (!sem_wait_pin(SEM_CLEAR, true, SEM_START_WAIT_MS) ||
        !sem_wait_pin(SEM_WR, true, SEM_START_WAIT_MS))
    {
        sem_fail(1U);
    }
#else
    /* Master: VALID_A / VALID_B are inputs. CLEAR, WR and RD are
     * outputs, all starting at their idle (high) level. */
    if (!sem_input(SEM_VALID_A) ||
        !sem_input(SEM_VALID_B) ||
        !sem_output(SEM_CLEAR, true) ||
        !sem_output(SEM_WR, true) ||
        !sem_output(SEM_RD, true))
    {
        sem_fail(1U);
    }
#endif

    /* Initialisation complete: MON2 on ("running"). */
    if (!sem_put(SEM_MON2, true))
    {
        sem_fail(1U);
    }

    for ( ; ; )
    {
#if SEM_D
        /* ================= Slave (RA8D) ================= */

        /* Stage 2: both return lines must be idle (high) before a
         * new exchange starts. */
        stage = 2U;
        if (!sem_get(SEM_CLEAR, &c_high) || !sem_get(SEM_WR, &w_high) ||
            !c_high || !w_high)
        {
            sem_fail(stage);
        }

        /* Stage 3: A exchange. Drive the word, offer it with
         * VALID_A, and hold both until the master confirms the read
         * by pulling CLEAR low. Then release the bus first and drop
         * VALID_A, in that order, and wait for CLEAR to return. */
        stage = 3U;
        if (!sem_drive_checked(sem_pattern(sem_a, SEM_SALT_A)) ||
            !sem_put(SEM_VALID_A, true))
        {
            sem_fail(stage);
        }
        if (!sem_wait_pin(SEM_CLEAR, false, first_wait ? SEM_START_WAIT_MS : SEM_WAIT_MS) ||
            !sem_hiz() ||
            !sem_put(SEM_VALID_A, false) ||
            !sem_wait_pin(SEM_CLEAR, true, SEM_WAIT_MS))
        {
            sem_fail(stage);
        }
        first_wait = false;
        sem_a++;
        sem_progress();

        /* Stage 4: offer the B grant with VALID_B and wait for the
         * master to answer, either with a word (WR low) or with an
         * empty return (CLEAR low). Both at once is not a legal
         * state. VALID_B low is the receive acknowledgement. */
        stage = 4U;
        if (!sem_get(SEM_WR, &w_high) || !w_high ||
            !sem_put(SEM_VALID_B, true))
        {
            sem_fail(stage);
        }
        {
            TickType_t start = xTaskGetTickCount();

            for ( ; ; )
            {
                if (!sem_get(SEM_WR, &w_high) || !sem_get(SEM_CLEAR, &c_high))
                {
                    sem_fail(stage);
                }
                if (!w_high && !c_high)
                {
                    sem_fail(stage);
                }
                if (!w_high)
                {
                    /* Stage 5: a B word is on the bus. Read and
                     * check it, acknowledge with VALID_B low, and
                     * wait for the master to release the bus and
                     * return WR high. */
                    stage = 5U;
                    if (!sem_read_data(&data))
                    {
                        sem_fail(stage);
                    }
                    sem_last     = data;
                    sem_expected = sem_pattern(sem_b, SEM_SALT_B);
                    if (data != sem_expected)
                    {
                        sem_ng++;
                        sem_fail(stage);
                    }
                    sem_b++;
                    if (!sem_put(SEM_VALID_B, false) ||
                        !sem_wait_pin(SEM_WR, true, SEM_WAIT_MS))
                    {
                        sem_fail(stage);
                    }
                    break;
                }
                if (!c_high)
                {
                    /* Empty return: the grant was not used. */
                    sem_empty++;
                    if (!sem_put(SEM_VALID_B, false) ||
                        !sem_wait_pin(SEM_CLEAR, true, SEM_WAIT_MS))
                    {
                        sem_fail(stage);
                    }
                    break;
                }
                if ((TickType_t) (xTaskGetTickCount() - start) >= pdMS_TO_TICKS(SEM_WAIT_MS))
                {
                    sem_fail(4U);
                }
                vTaskDelay(1U);
            }
        }
#else
        /* ================= Master (RA8P) ================= */

        /* Stage 2: wait for the slave to offer an A word (VALID_A)
         * or a B grant (VALID_B). Both at once is not a legal
         * state. */
        stage = 2U;
        {
            TickType_t start = xTaskGetTickCount();

            for ( ; ; )
            {
                if (!sem_get(SEM_VALID_A, &a_high) || !sem_get(SEM_VALID_B, &b_high))
                {
                    sem_fail(stage);
                }
                if (a_high && b_high)
                {
                    sem_fail(stage);
                }
                if (a_high || b_high)
                {
                    break;
                }
                if ((TickType_t) (xTaskGetTickCount() - start) >= pdMS_TO_TICKS(offer_wait_ms))
                {
                    sem_fail(stage);
                }
                vTaskDelay(1U);
            }
        }
        /* The first offer has arrived: from here on, waits use the
         * running timeout. */
        offer_wait_ms = SEM_WAIT_MS;

        if (a_high)
        {
            /* Stage 3: A exchange. The word is held on the bus for
             * the whole offer; the RD pulse only marks the read
             * moment (the slave does not watch RD in this sample).
             * Confirm the read with CLEAR low, and return CLEAR
             * high once VALID_A has dropped. */
            stage = 3U;
            if (!sem_put(SEM_RD, false))
            {
                sem_fail(stage);
            }
            R_BSP_SoftwareDelay(2U, BSP_DELAY_UNITS_MICROSECONDS);
            if (!sem_read_data(&data) || !sem_put(SEM_RD, true))
            {
                sem_fail(stage);
            }
            sem_last     = data;
            sem_expected = sem_pattern(sem_a, SEM_SALT_A);
            if (data != sem_expected)
            {
                sem_ng++;
                sem_fail(stage);
            }
            if (!sem_put(SEM_CLEAR, false) ||
                !sem_wait_pin(SEM_VALID_A, false, SEM_WAIT_MS) ||
                !sem_put(SEM_CLEAR, true))
            {
                sem_fail(stage);
            }
            sem_a++;
            sem_progress();
        }
        else
        {
            /* Stage 4: a B grant is open. Every fourth grant is
             * returned empty (CLEAR low pulse) so that path stays
             * exercised; the rest carry one B word. */
            stage = 4U;
            if (0U == (sem_a & 3U))
            {
                if (!sem_put(SEM_CLEAR, false) ||
                    !sem_wait_pin(SEM_VALID_B, false, SEM_WAIT_MS) ||
                    !sem_put(SEM_CLEAR, true))
                {
                    sem_fail(stage);
                }
                sem_empty++;
            }
            else
            {
                /* Stage 5: drive the word and pull WR low. Hold
                 * both until the slave acknowledges with VALID_B
                 * low, then release the bus and return WR high. */
                stage = 5U;
                if (!sem_drive_checked(sem_pattern(sem_b, SEM_SALT_B)) ||
                    !sem_put(SEM_WR, false))
                {
                    sem_fail(stage);
                }
                if (!sem_wait_pin(SEM_VALID_B, false, SEM_WAIT_MS) ||
                    !sem_hiz() ||
                    !sem_put(SEM_WR, true))
                {
                    sem_fail(stage);
                }
                sem_b++;
            }
        }
#endif
        vTaskDelay(1U);
    }
}

#endif /* SEM_SAMPLE_H */
