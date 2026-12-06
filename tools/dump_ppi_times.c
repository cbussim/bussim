#include "seqgen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void)
{
    seqgen_cfg_t cfg; seqgen_default_cfg(&cfg);
    seqgen_out_t out; memset(&out, 0, sizeof(out));
    out.events_cap = 16384; out.words_cap = 49152;
    out.events = (ev_t *)malloc(sizeof(ev_t) * out.events_cap);
    out.words = (uint16_t *)malloc(sizeof(uint16_t) * out.words_cap);
    if (seqgen_generate(&cfg, &out) != 0) { printf("gen fail\n"); return 1; }
    const seq_desc_t * d = &out.descs[0];
    for (uint32_t i = 0; i < d->n_events; i++) {
        const ev_t * e = &d->events[i];
        if (e->action == EV_PRESENT) printf("%llu\n", (unsigned long long) e->time);
    }
    return 0;
}
