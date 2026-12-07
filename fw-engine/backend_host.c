#include "backend_host.h"
#include <string.h>

static uint64_t hb_now64(void *ctx)
{
    host_backend_t *hb = (host_backend_t *) ctx;
    return (hb->epoch << hb->width_bits) | hb->raw;
}

static void hb_present(void *ctx, uint16_t region, uint32_t offset, uint32_t length)
{
    host_backend_t *hb = (host_backend_t *) ctx;
    hb->present_base = hb->served;
    hb->started_at = hb_now64(ctx);
    hb->present_active = true;
    hb->present_len = length;
    hb->present_done = 0;
    hb->consume_acc = 0.0;
    if (hb->n_presents < HOST_MAX_PRESENT_LOG)
    {
        hb->presents[hb->n_presents].region = region;
        hb->presents[hb->n_presents].offset = offset;
        hb->presents[hb->n_presents].length = length;
        hb->presents[hb->n_presents].at = hb_now64(ctx);
        hb->n_presents++;
    }
}

static void hb_present_clear(void *ctx)
{
    host_backend_t *hb = (host_backend_t *) ctx;
    hb->present_active = false;
}

static uint64_t hb_served(void *ctx)
{
    return ((host_backend_t *) ctx)->served;
}

static uint64_t hb_present_base(void *ctx)
{
    return ((host_backend_t *) ctx)->present_base;
}

static uint64_t hb_present_started_at(void *ctx)
{
    return ((host_backend_t *) ctx)->started_at;
}

static void hb_irq(void *ctx, int line, int value)
{
    host_backend_t *hb = (host_backend_t *) ctx;
    if (line < 0 || line >= 16) return;
    if (hb->irq[line] != value && hb->n_irq_log < HOST_MAX_IRQ_LOG)
    {
        hb->irq_log[hb->n_irq_log].line = line;
        hb->irq_log[hb->n_irq_log].value = value;
        hb->irq_log[hb->n_irq_log].at = hb_now64(ctx);
        hb->n_irq_log++;
    }
    hb->irq[line] = value;
}

void host_backend_init(host_backend_t *hb, uint32_t width_bits, double rate)
{
    memset(hb, 0, sizeof(*hb));
    hb->width_bits = width_bits;
    hb->rate = rate;
    hb->peer_enabled = true;
}

static int hb_present_arm(void *ctx, uint16_t region, uint32_t offset,
                          uint32_t length, uint64_t at)
{
    host_backend_t *hb = (host_backend_t *) ctx;
    hb->arm_count++;
    hb->arm_region = region;
    hb->arm_offset = offset;
    hb->arm_length = length;
    hb->arm_at = at;
    hb->arm_now = hb_now64(ctx);
    return 0;
}

backend_t host_backend_iface(host_backend_t *hb)
{
    backend_t b;
    memset(&b, 0, sizeof(b));   /* 任意フィールドの未設定を NULL に保つ */
    b.now64 = hb_now64;
    b.present_arm = hb_present_arm;
    b.present = hb_present;
    b.present_clear = hb_present_clear;
    b.served_total = hb_served;
    b.present_base = hb_present_base;
    b.present_started_at = hb_present_started_at;
    b.irq_set = hb_irq;
    b.ctx = hb;
    return b;
}

uint64_t host_backend_now(host_backend_t *hb) { return hb_now64(hb); }

void host_backend_advance(host_backend_t *hb, uint64_t dt)
{
    uint64_t total = hb->raw + dt;
    if (hb->width_bits >= 64)
    {
        hb->raw = total;
    }
    else
    {
        hb->epoch += total >> hb->width_bits;
        hb->raw = total & ((1ull << hb->width_bits) - 1ull);
    }
    if (hb->present_active && hb->peer_enabled && hb->rate > 0.0)
    {
        hb->consume_acc += hb->rate * (double) dt;
        uint32_t take = (uint32_t) hb->consume_acc;
        uint32_t remain = hb->present_len - hb->present_done;
        if (take > remain) take = remain;
        hb->consume_acc -= (double) take;
        hb->present_done += take;
        hb->served += take;
    }
}
