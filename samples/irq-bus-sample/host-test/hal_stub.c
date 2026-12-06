/* Pin/wire model for the claim-sample host test.
 *
 * The two boards share six control wires and a 16-bit data bus.
 * The sample sources address pins by their own board's pin
 * constants, which differ between the boards (and some constants
 * collide, e.g. P609 is the slave's D8 and the master's D7), so
 * every access is resolved through the calling side: the side
 * comes from the calling task, and IRQ delivery switches the
 * context to the receiving side before invoking the callback,
 * so pin reads inside a callback resolve on the receiving board
 * (as they do in a real interrupt handler).
 *
 * A control wire has one driving side. A falling edge delivers
 * the bound IRQ callback synchronously, unless the receiving
 * side is inside a critical section, in which case the edge is
 * pended and delivered when the section exits (the real ICU /
 * interrupt-mask behaviour the design's ordering rules rely on).
 *
 * The data bus resolves per bit: the side whose pins are
 * configured as outputs drives. Both sides driving at once is a
 * conflict and is counted (transitions into the conflict state).
 */
#include "hal_data.h"
#include "harness.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---- wires ---- */

enum
{
    W_D0 = 0, W_D15 = 15,
    W_CLEAR = 16, W_VALIDA, W_VALIDB, W_IRQ2, W_IRQ0, W_WR,
    W_LOCAL, W_NONE
};

#define PIN(port, pin) (((port) << 8) | (pin))

static int wire_of(int side, bsp_io_port_pin_t pin)
{
    uint32_t p = (uint32_t) pin;
    if (SIDE_SLAVE == side)
    {
        switch (p)
        {
            case PIN(6, 1):  return W_D0 + 0;
            case PIN(6, 2):  return W_D0 + 1;
            case PIN(6, 3):  return W_D0 + 2;
            case PIN(6, 4):  return W_D0 + 3;
            case PIN(6, 5):  return W_D0 + 4;
            case PIN(6, 6):  return W_D0 + 5;
            case PIN(6, 7):  return W_D0 + 6;
            case PIN(10, 0): return W_D0 + 7;
            case PIN(6, 9):  return W_D0 + 8;
            case PIN(6, 10): return W_D0 + 9;
            case PIN(6, 11): return W_D0 + 10;
            case PIN(6, 12): return W_D0 + 11;
            case PIN(6, 13): return W_D0 + 12;
            case PIN(6, 14): return W_D0 + 13;
            case PIN(6, 15): return W_D0 + 14;
            case PIN(10, 8): return W_D0 + 15;
            case PIN(5, 10): return W_CLEAR;
            case PIN(5, 6):  return W_VALIDA;
            case PIN(5, 5):  return W_VALIDB;
            case PIN(5, 9):  return W_IRQ2;
            case PIN(2, 6):  return W_IRQ0;
            case PIN(10, 10): return W_WR;
            default:         return W_LOCAL;    /* MON1 / MON2 */
        }
    }
    if (SIDE_MASTER == side)
    {
        switch (p)
        {
            case PIN(3, 2):  return W_D0 + 0;
            case PIN(3, 1):  return W_D0 + 1;
            case PIN(3, 0):  return W_D0 + 2;
            case PIN(1, 12): return W_D0 + 3;
            case PIN(1, 13): return W_D0 + 4;
            case PIN(1, 14): return W_D0 + 5;
            case PIN(1, 15): return W_D0 + 6;
            case PIN(6, 9):  return W_D0 + 7;
            case PIN(10, 11): return W_D0 + 8;
            case PIN(10, 12): return W_D0 + 9;
            case PIN(10, 13): return W_D0 + 10;
            case PIN(10, 14): return W_D0 + 11;
            case PIN(6, 10): return W_D0 + 12;
            case PIN(6, 11): return W_D0 + 13;
            case PIN(6, 12): return W_D0 + 14;
            case PIN(6, 13): return W_D0 + 15;
            case PIN(1, 1):  return W_CLEAR;
            case PIN(1, 2):  return W_VALIDA;
            case PIN(1, 3):  return W_VALIDB;
            case PIN(1, 0):  return W_IRQ2;
            case PIN(4, 0):  return W_IRQ0;
            case PIN(6, 14): return W_WR;
            default:         return W_LOCAL;    /* RD / MON1 / report LED */
        }
    }
    return W_NONE;
}

static int wire_owner(int wire)    /* side that may drive a control wire */
{
    switch (wire)
    {
        case W_CLEAR:  return SIDE_MASTER;
        case W_WR:     return SIDE_MASTER;
        case W_VALIDA: return SIDE_SLAVE;
        case W_VALIDB: return SIDE_SLAVE;
        case W_IRQ2:   return SIDE_SLAVE;
        case W_IRQ0:   return SIDE_SLAVE;
        default:       return 0;
    }
}

/* ---- state ---- */

static uint8_t s_data_out[3][16];
static uint8_t s_data_lvl[3][16];
static uint8_t s_ctrl_lvl[W_WR - W_CLEAR + 1];    /* indexed by wire - W_CLEAR */

static uint32_t s_conflicts = 0;
static uint64_t s_conflict_first_us = 0;
static int s_conflict_now = 0;
static uint32_t s_deferred = 0;
static uint32_t s_unexpected = 0;

/* Local (board-only) pin levels: RD, monitor LEDs. */
struct local_pin { int side; uint32_t pin; uint8_t lvl; };
static struct local_pin s_locals[32];
static uint32_t s_locals_n = 0;

/* Separation measurements (case (a) evidence). */
static uint64_t s_last_clear_fall = 0;
static int s_clear_fall_valid = 0;
static uint64_t s_last_va_fall = 0;
static int s_va_fall_valid = 0;
static uint64_t s_min_claim_offer = UINT64_MAX;
static uint64_t s_min_va_claim = UINT64_MAX;

/* ---- trace ring ---- */

enum { TR_CTRL = 1, TR_DCFG, TR_DELIVER, TR_CONFLICT, TR_DEFER };
struct trace_ent { uint64_t t; uint8_t side; uint8_t kind; uint8_t wire; uint8_t lvl; };
static struct trace_ent s_trace[512];
static uint32_t s_trace_pos = 0;

static void trace(int side, int kind, int wire, int lvl)
{
    struct trace_ent * e = &s_trace[s_trace_pos % 512U];
    e->t = g_now_us;
    e->side = (uint8_t) side;
    e->kind = (uint8_t) kind;
    e->wire = (uint8_t) wire;
    e->lvl = (uint8_t) lvl;
    s_trace_pos++;
}

static const char * wire_name(int w)
{
    switch (w)
    {
        case W_CLEAR: return "CLEAR";
        case W_VALIDA: return "VALID_A";
        case W_VALIDB: return "VALID_B";
        case W_IRQ2: return "IRQ2";
        case W_IRQ0: return "IRQ0";
        case W_WR: return "WR";
        default: return "DATA";
    }
}

void harness_dump_trace(void)
{
    uint32_t n = (s_trace_pos < 512U) ? s_trace_pos : 512U;
    uint32_t i;
    fprintf(stderr, "---- wire trace (last %lu events) ----\n", (unsigned long) n);
    for (i = 0; i < n; i++)
    {
        const struct trace_ent * e = &s_trace[(s_trace_pos - n + i) % 512U];
        fprintf(stderr, "  t=%llu.%03llu ms side=%s kind=%d wire=%s lvl=%u\n",
                (unsigned long long) (e->t / 1000ULL),
                (unsigned long long) (e->t % 1000ULL),
                (SIDE_SLAVE == e->side) ? "SLAVE" : "MASTER",
                (int) e->kind, wire_name(e->wire), (unsigned) e->lvl);
    }
}

/* ---- IRQ binding and delivery ---- */

enum { IRQ_CLEAR = 0, IRQ_WR, IRQ_IRQ0, IRQ_IRQ2, IRQ_N };

extern void sample_clear_callback(external_irq_callback_args_t * p_args);
extern void sample_wr_callback(external_irq_callback_args_t * p_args);
extern void sample_irq0_callback(external_irq_callback_args_t * p_args);
extern void sample_irq_callback(external_irq_callback_args_t * p_args);

struct irq_slot
{
    void (* cb)(external_irq_callback_args_t * p_args);
    int side;
    int enabled;
    uint32_t pending;
};
static struct irq_slot s_irq[IRQ_N];
static external_irq_callback_args_t s_dummy_args;

static int irq_of_wire(int wire)
{
    switch (wire)
    {
        case W_CLEAR: return IRQ_CLEAR;
        case W_WR:    return IRQ_WR;
        case W_IRQ0:  return IRQ_IRQ0;
        case W_IRQ2:  return IRQ_IRQ2;
        default:      return -1;
    }
}

static void invoke_irq(int id)
{
    struct irq_slot * s = &s_irq[id];
    task_ctx_t * save = tls_task;
    tls_task = harness_task_of_side(s->side);
    trace(s->side, TR_DELIVER, 0, (uint8_t) id);
    s->cb(&s_dummy_args);
    tls_task = save;
}

static void deliver_edge(int wire)
{
    int id = irq_of_wire(wire);
    struct irq_slot * s;
    if (id < 0)
    {
        return;
    }
    s = &s_irq[id];
    if ((NULL == s->cb) || !s->enabled)
    {
        return;
    }
    if (harness_crit_depth(s->side) > 0)
    {
        s->pending++;
        s_deferred++;
        trace(s->side, TR_DEFER, wire, 0);
        return;
    }
    invoke_irq(id);
}

void harness_deliver_pending(int side)
{
    int i;
    for (i = 0; i < IRQ_N; i++)
    {
        if (s_irq[i].side == side)
        {
            while (s_irq[i].pending > 0U)
            {
                s_irq[i].pending--;
                invoke_irq(i);
            }
        }
    }
}

/* ---- conflict evaluation ---- */

static void eval_conflict(void)
{
    int now = 0;
    int i;
    for (i = 0; i < 16; i++)
    {
        if (s_data_out[SIDE_SLAVE][i] && s_data_out[SIDE_MASTER][i])
        {
            now = 1;
            break;
        }
    }
    if (now && !s_conflict_now)
    {
        s_conflicts++;
        if (0ULL == s_conflict_first_us)
        {
            s_conflict_first_us = g_now_us;
        }
        trace(0, TR_CONFLICT, W_D0, 0);
    }
    s_conflict_now = now;
}

/* ---- FSP objects ---- */

ioport_instance_ctrl_t g_ioport_ctrl;
external_irq_instance_ctrl_t g_ext_irq_clear_ctrl = { 1 };
external_irq_instance_ctrl_t g_ext_irq_wr_ctrl = { 2 };
external_irq_instance_ctrl_t g_external_irq0_ctrl = { 3 };
external_irq_instance_ctrl_t g_external_irq2_ctrl = { 4 };
const external_irq_cfg_t g_ext_irq_clear_cfg = { 0 };
const external_irq_cfg_t g_ext_irq_wr_cfg = { 0 };
const external_irq_cfg_t g_external_irq0_cfg = { 0 };
const external_irq_cfg_t g_external_irq2_cfg = { 0 };

void harness_pins_init(void)
{
    memset(s_data_out, 0, sizeof(s_data_out));
    memset(s_data_lvl, 0, sizeof(s_data_lvl));
    s_ctrl_lvl[W_CLEAR - W_CLEAR] = 1;
    s_ctrl_lvl[W_VALIDA - W_CLEAR] = 0;
    s_ctrl_lvl[W_VALIDB - W_CLEAR] = 0;
    s_ctrl_lvl[W_IRQ2 - W_CLEAR] = 1;
    s_ctrl_lvl[W_IRQ0 - W_CLEAR] = 1;
    s_ctrl_lvl[W_WR - W_CLEAR] = 1;
}

/* ---- IOPORT ---- */

fsp_err_t R_IOPORT_PinCfg(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, uint32_t cfg)
{
    int side = (NULL != tls_task) ? tls_task->side : 0;
    int w = wire_of(side, pin);
    FSP_PARAMETER_NOT_USED(p_ctrl);
    if ((W_D0 <= w) && (w <= W_D15))
    {
        uint8_t out = (0U != (cfg & IOPORT_CFG_PORT_DIRECTION_OUTPUT)) ? 1U : 0U;
        if (s_data_out[side][w - W_D0] != out)
        {
            s_data_out[side][w - W_D0] = out;
            trace(side, TR_DCFG, w, out);
            eval_conflict();
        }
    }
    return FSP_SUCCESS;
}

fsp_err_t R_IOPORT_PinWrite(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t level)
{
    int side = (NULL != tls_task) ? tls_task->side : 0;
    int w = wire_of(side, pin);
    uint8_t lvl = (BSP_IO_LEVEL_HIGH == level) ? 1U : 0U;
    FSP_PARAMETER_NOT_USED(p_ctrl);

    if ((W_D0 <= w) && (w <= W_D15))
    {
        s_data_lvl[side][w - W_D0] = lvl;
        return FSP_SUCCESS;
    }
    if (W_LOCAL == w)
    {
        uint32_t i;
        for (i = 0; i < s_locals_n; i++)
        {
            if ((s_locals[i].side == side) && (s_locals[i].pin == (uint32_t) pin))
            {
                s_locals[i].lvl = lvl;
                return FSP_SUCCESS;
            }
        }
        if (s_locals_n < 32U)
        {
            s_locals[s_locals_n].side = side;
            s_locals[s_locals_n].pin = (uint32_t) pin;
            s_locals[s_locals_n].lvl = lvl;
            s_locals_n++;
        }
        return FSP_SUCCESS;
    }
    if ((W_CLEAR <= w) && (w <= W_WR))
    {
        uint8_t old;
        if (side != wire_owner(w))
        {
            s_unexpected++;
            return FSP_SUCCESS;
        }
        old = s_ctrl_lvl[w - W_CLEAR];
        if (old == lvl)
        {
            return FSP_SUCCESS;
        }
        s_ctrl_lvl[w - W_CLEAR] = lvl;
        trace(side, TR_CTRL, w, lvl);
        if (W_CLEAR == w)
        {
            if (0U == lvl)
            {
                if (s_va_fall_valid)
                {
                    uint64_t sep = g_now_us - s_last_va_fall;
                    if (sep < s_min_va_claim)
                    {
                        s_min_va_claim = sep;
                    }
                }
                s_last_clear_fall = g_now_us;
                s_clear_fall_valid = 1;
            }
        }
        if ((W_VALIDA == w) && (1U == lvl) && s_clear_fall_valid)
        {
            uint64_t sep = g_now_us - s_last_clear_fall;
            if (sep < s_min_claim_offer)
            {
                s_min_claim_offer = sep;
            }
            s_clear_fall_valid = 0;
        }
        if ((W_VALIDA == w) && (0U == lvl))
        {
            s_last_va_fall = g_now_us;
            s_va_fall_valid = 1;
        }
        if (0U == lvl)    /* falling edge */
        {
            deliver_edge(w);
        }
        return FSP_SUCCESS;
    }
    return FSP_SUCCESS;
}

fsp_err_t R_IOPORT_PinRead(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t * p_level)
{
    int side = (NULL != tls_task) ? tls_task->side : 0;
    int w = wire_of(side, pin);
    FSP_PARAMETER_NOT_USED(p_ctrl);

    if ((W_D0 <= w) && (w <= W_D15))
    {
        int i = w - W_D0;
        uint8_t lvl = 0;
        if (s_data_out[SIDE_SLAVE][i])
        {
            lvl = s_data_lvl[SIDE_SLAVE][i];
        }
        else if (s_data_out[SIDE_MASTER][i])
        {
            lvl = s_data_lvl[SIDE_MASTER][i];
        }
        *p_level = (0U != lvl) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
        return FSP_SUCCESS;
    }
    if ((W_CLEAR <= w) && (w <= W_WR))
    {
        *p_level = (0U != s_ctrl_lvl[w - W_CLEAR]) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
        return FSP_SUCCESS;
    }
    /* Local pins read back what this side last wrote (default Low). */
    {
        uint32_t i;
        *p_level = BSP_IO_LEVEL_LOW;
        for (i = 0; i < s_locals_n; i++)
        {
            if ((s_locals[i].side == side) && (s_locals[i].pin == (uint32_t) pin))
            {
                *p_level = (0U != s_locals[i].lvl) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
                break;
            }
        }
    }
    return FSP_SUCCESS;
}

/* ---- ICU ---- */

fsp_err_t R_ICU_ExternalIrqOpen(external_irq_instance_ctrl_t * p_ctrl, external_irq_cfg_t const * p_cfg)
{
    FSP_PARAMETER_NOT_USED(p_cfg);
    if (p_ctrl == &g_ext_irq_clear_ctrl)
    {
        s_irq[IRQ_CLEAR].cb = sample_clear_callback;
        s_irq[IRQ_CLEAR].side = SIDE_SLAVE;
    }
    else if (p_ctrl == &g_ext_irq_wr_ctrl)
    {
        s_irq[IRQ_WR].cb = sample_wr_callback;
        s_irq[IRQ_WR].side = SIDE_SLAVE;
    }
    else if (p_ctrl == &g_external_irq0_ctrl)
    {
        s_irq[IRQ_IRQ0].cb = sample_irq0_callback;
        s_irq[IRQ_IRQ0].side = SIDE_MASTER;
    }
    else if (p_ctrl == &g_external_irq2_ctrl)
    {
        s_irq[IRQ_IRQ2].cb = sample_irq_callback;
        s_irq[IRQ_IRQ2].side = SIDE_MASTER;
    }
    return FSP_SUCCESS;
}

fsp_err_t R_ICU_ExternalIrqEnable(external_irq_instance_ctrl_t * p_ctrl)
{
    if (p_ctrl == &g_ext_irq_clear_ctrl) { s_irq[IRQ_CLEAR].enabled = 1; }
    else if (p_ctrl == &g_ext_irq_wr_ctrl) { s_irq[IRQ_WR].enabled = 1; }
    else if (p_ctrl == &g_external_irq0_ctrl) { s_irq[IRQ_IRQ0].enabled = 1; }
    else if (p_ctrl == &g_external_irq2_ctrl) { s_irq[IRQ_IRQ2].enabled = 1; }
    return FSP_SUCCESS;
}

/* ---- B2 helper (bench-project LED helper; no-op here) ---- */

void b2_start_blink(uint32_t a, uint32_t b, uint32_t c)
{
    FSP_PARAMETER_NOT_USED(a);
    FSP_PARAMETER_NOT_USED(b);
    FSP_PARAMETER_NOT_USED(c);
}

/* ---- accessors for the test main ---- */

uint32_t harness_conflict_count(void) { return s_conflicts; }
uint64_t harness_conflict_first_us(void) { return s_conflict_first_us; }
uint32_t harness_deferred_count(void) { return s_deferred; }
uint32_t harness_unexpected_write_count(void) { return s_unexpected; }
uint64_t harness_min_claim_to_offer_us(void) { return s_min_claim_offer; }
uint64_t harness_min_vafall_to_claim_us(void) { return s_min_va_claim; }
