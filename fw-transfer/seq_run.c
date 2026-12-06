/*
 * seq_run.c - 共通実行手順の実装
 */
#include "seq_run.h"
#include <string.h>

int seq_runner_exec(seq_runner_t * r, tb_t * tb, double rate_words_per_us,
                    uint64_t t_limit)
{
    memset(r, 0, sizeof(*r));
    if (tb->state != TB_ST_COMMITTED) return -1;

    seq_desc_t descs[SEQ_MAX_SEQS];
    uint32_t ns = tb_seq_count(tb);
    const seq_desc_t * src = tb_descs(tb);
    for (uint32_t i = 0; i < ns; i++) {
        descs[i] = src[i];
        uint32_t cnt = 0;
        descs[i].events = tb_seq_events(tb, i, &cnt);
        descs[i].n_events = cnt;
    }
    region_desc_t regs[SEQ_MAX_REGIONS];
    uint32_t nr = tb_region_count(tb);
    for (uint32_t i = 0; i < nr; i++) {
        uint32_t loaded = 0;
        (void)tb_region_words(tb, i, &loaded);
        regs[i].id = tb_region_id(tb, i);
        regs[i].capacity_words = tb_region_capacity(tb, i);
        regs[i].loaded_words = loaded;
        regs[i].generation = tb_region_generation(tb, i);
        regs[i].owner_seq = -1;
    }

    host_backend_init(&r->hb, 32, rate_words_per_us);
    backend_t be = host_backend_iface(&r->hb);
    engine_t * e = engine_create(&be, descs, ns, NULL, 0, regs, nr);
    if (e == NULL) return -2;
    r->eng = e;
    r->m.validate_errors = engine_validate(e);
    engine_set_timing(e, 200, 2000);
    if (!engine_start_check(e)) return -3;
    engine_start(e, 0);

    int guard = 0;
    while (!engine_all_done(e) && host_backend_now(&r->hb) < t_limit &&
           guard++ < 2000000) {
        host_backend_advance(&r->hb, 10);
        engine_step(e);
    }

    seq_run_metrics_t * m = &r->m;
    m->all_done = engine_all_done(e);
    m->end_t = host_backend_now(&r->hb);
    m->served = r->hb.served;
    m->log_count = engine_log_count(e);
    for (uint32_t i = 0; i < m->log_count; i++) {
        const exec_log_t * l = engine_log(e, i);
        if (l->action == EV_PRESENT) {
            m->presents++;
            if (l->delay > m->max_delay) m->max_delay = l->delay;
            switch (l->result) {
            case RES_OK:         m->ok++; break;
            case RES_LATE:       m->late++; break;
            case RES_CONTENTION: m->contention++; break;
            default:             m->other++; break;
            }
        }
        if (l->result == RES_DATA_UNDERRUN) m->underrun++;
    }
    return 0;
}
