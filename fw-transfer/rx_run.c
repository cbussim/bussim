/*
 * rx_run.c - 受信・実行プログラム（ホスト版。RA8D 側の役割）
 *
 * フレーム列ファイルを読み、table_builder で検証・構築し、
 * 確定したら fw-engine で実行する。異常時は安全停止し、
 * 理由を明示して終わる（部分的な表は実行しない）。
 * 実行後は EXECLOG フレーム（0x36）を別ファイルへ書き出す。
 *
 * 使い方： rx_run [frames.bin] [--rate 0.14] [--execlog log.bin]
 *          [--ev-cap 6400] [--word-cap 262144] [--tlimit 6000000]
 *
 * 既定の容量は SRAM 案A の規模感（イベント 6,400件）に
 * 合わせてある。標準シーケンス（6,213件）は収まり、
 * 20通/機条件（36,139件）は容量で拒否される。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_run.h"

static uint8_t frame_buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];

/* ストリームから1フレーム読む。1=読めた、0=EOF、負数=形式異常 */
static int read_frame(FILE * f, uint32_t * len_out)
{
    uint8_t head[5];
    size_t n = fread(head, 1, 5, f);
    if (n == 0) return 0;
    if (n < 5) return -1;
    if (head[0] != SEQ_SYNC0 || head[1] != SEQ_SYNC1) return -2;
    uint32_t plen = seq_get_u16(head + 3);
    if (plen > SEQ_MAX_PAYLOAD) return -3;
    memcpy(frame_buf, head, 5);
    if (plen + 2u > 0) {
        size_t m = fread(frame_buf + 5, 1, plen + 2u, f);
        if (m < plen + 2u) return -4;
    }
    *len_out = plen + SEQ_FRAME_OVERHEAD;
    return 1;
}

int main(int argc, char ** argv)
{
    const char * in_path = "frames.bin";
    const char * log_path = NULL;
    double rate = 0.14;   /* 7語/50µs */
    uint32_t ev_cap = 6400, word_cap = 262144;
    uint64_t tlimit = 6000000;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rate") == 0 && i + 1 < argc)
            rate = strtod(argv[++i], NULL);
        else if (strcmp(argv[i], "--execlog") == 0 && i + 1 < argc)
            log_path = argv[++i];
        else if (strcmp(argv[i], "--ev-cap") == 0 && i + 1 < argc)
            ev_cap = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--word-cap") == 0 && i + 1 < argc)
            word_cap = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--tlimit") == 0 && i + 1 < argc)
            tlimit = strtoull(argv[++i], NULL, 0);
        else if (argv[i][0] != '-')
            in_path = argv[i];
    }

    FILE * f = fopen(in_path, "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", in_path);
        return 2;
    }
    static ev_t ev_buf[40000];
    static uint16_t word_buf[300000];
    if (ev_cap > 40000u || word_cap > 300000u) {
        fprintf(stderr, "cap exceeds this host build's buffers\n");
        return 2;
    }
    static tb_t tb;
    tb_init(&tb, ev_buf, ev_cap, word_buf, word_cap);

    int started = 0;
    uint32_t n_frames = 0;
    for (;;) {
        uint32_t len = 0;
        int rr = read_frame(f, &len);
        if (rr == 0) break;
        if (rr < 0) {
            printf("rx_run: stream format error (%d) at frame %u -- SAFE STOP\n",
                   rr, n_frames);
            fclose(f);
            return 1;
        }
        n_frames++;
        uint8_t type = frame_buf[2];
        tb_result_t r = tb_frame(&tb, frame_buf, len);
        if (r == TB_COMMITTED) {
            printf("rx_run: table committed (events=%u words=%u)\n",
                   tb.ev_received, tb.words_received);
            continue;
        }
        if (r == TB_OK && type == SEQ_TYPE_START) {
            started = 1;
            printf("rx_run: START accepted (CRC verified)\n");
            continue;
        }
        if (r != TB_OK) {
            printf("rx_run: transfer rejected: tb_result=%d at frame %u "
                   "-- SAFE STOP (nothing executed)\n", (int)r, n_frames);
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    if (!started) {
        printf("rx_run: no valid START -- nothing executed\n");
        return 1;
    }

    static seq_runner_t runner;
    int rc = seq_runner_exec(&runner, &tb, rate, tlimit);
    if (rc != 0) {
        printf("rx_run: runner failed: %d\n", rc);
        return 1;
    }
    const seq_run_metrics_t * m = &runner.m;
    printf("rx_run: validate_err=%u done=%d end_t=%llu presents=%u ok=%u "
           "late=%u contention=%u other=%u underrun=%u max_delay=%lld "
           "served=%llu log=%u\n",
           m->validate_errors, m->all_done,
           (unsigned long long)m->end_t, m->presents, m->ok, m->late,
           m->contention, m->other, m->underrun, (long long)m->max_delay,
           (unsigned long long)m->served, m->log_count);

    if (log_path != NULL) {
        FILE * lf = fopen(log_path, "wb");
        if (lf != NULL) {
            static uint8_t lf_buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
            static uint8_t payload[SEQ_MAX_PAYLOAD];
            uint32_t idx = 0, total = engine_log_count(runner.eng);
            while (idx < total) {
                uint32_t cnt = total - idx;
                if (cnt > SEQ_LOG_MAX_RECS) cnt = SEQ_LOG_MAX_RECS;
                seq_put_u32(payload + 0, idx);
                seq_put_u16(payload + 4, (uint16_t)cnt);
                for (uint32_t i = 0; i < cnt; i++)
                    seq_logrec_pack(engine_log(runner.eng, idx + i),
                                    payload + 6 + i * SEQ_LOGREC_SIZE);
                uint32_t fl = seq_frame_build(lf_buf, sizeof(lf_buf),
                                              SEQ_TYPE_EXECLOG, payload,
                                              6u + cnt * SEQ_LOGREC_SIZE);
                fwrite(lf_buf, 1, fl, lf);
                idx += cnt;
            }
            fclose(lf);
            printf("rx_run: execlog frames written (%u entries) -> %s\n",
                   total, log_path);
        }
    }
    return m->all_done ? 0 : 1;
}
