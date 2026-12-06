/*
 * stub_check_send.c -- PCスタブ (PCアプリの代わり、ホスト用)。
 *
 * 生成器が出したフレーム列ファイル (pc-to-device stream) を読み、
 * フレーム単位で装置側へ送り、EXECLOG を受けて件数を数える。
 * EXECLOG の受領判定は pc_send.c と同じ形 (終端フレーム、開始位置の
 * 照合、総数の一致)。
 *
 * 使い方: stub_check_send <stream.bin> --udp HOST:PORT --reply-port N
 *                         [--execlog-out FILE]
 * 終了コード: 0 = EXECLOG が完結、2 = それ以外。
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../udp_io.h"
#include "../seq_codec.h"

static udp_chan_t g_udp;

int main(int argc, char ** argv)
{
    const char * bin_path = NULL;
    const char * udp_target = NULL;
    const char * execlog_out = NULL;
    uint16_t reply_port = 0;

    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--udp") == 0 && i + 1 < argc)
            udp_target = argv[++i];
        else if (strcmp(argv[i], "--reply-port") == 0 && i + 1 < argc)
            reply_port = (uint16_t) strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--execlog-out") == 0 && i + 1 < argc)
            execlog_out = argv[++i];
        else if (argv[i][0] != '-')
            bin_path = argv[i];
    }
    if (NULL == bin_path || NULL == udp_target || 0 == reply_port)
    {
        fprintf(stderr, "usage: stub_check_send <stream.bin> --udp "
                "HOST:PORT --reply-port N [--execlog-out FILE]\n");
        return 2;
    }

    FILE * f = fopen(bin_path, "rb");
    if (NULL == f) { fprintf(stderr, "cannot open %s\n", bin_path); return 2; }
    static uint8_t stream[65536];
    size_t slen = fread(stream, 1, sizeof(stream), f);
    fclose(f);

    char host[64];
    const char * colon = strrchr(udp_target, ':');
    if (NULL == colon || (size_t) (colon - udp_target) >= sizeof(host))
    {
        fprintf(stderr, "--udp expects HOST:PORT\n");
        return 2;
    }
    memcpy(host, udp_target, (size_t) (colon - udp_target));
    host[colon - udp_target] = '\0';
    unsigned uport = (unsigned) strtoul(colon + 1, NULL, 0);
    if (udp_set_target(&g_udp, host, (uint16_t) uport, reply_port) != 0)
    {
        fprintf(stderr, "udp setup failed\n");
        return 2;
    }

    /* フレーム列を1フレームずつ送る */
    uint32_t off = 0, frames = 0;
    while (off < slen)
    {
        uint8_t type; const uint8_t * pl; uint32_t plen, consumed;
        if (seq_frame_parse(stream + off, (uint32_t) (slen - off),
                            &type, &pl, &plen, &consumed) != SEQ_OK ||
            consumed == 0u)
        {
            fprintf(stderr, "stream parse failed at %u\n", off);
            return 2;
        }
        if (udp_send_frame(&g_udp, stream + off, consumed) != 0)
        {
            fprintf(stderr, "send failed at frame %u\n", frames);
            return 2;
        }
        off += consumed;
        frames++;
        usleep(2000);
    }
    printf("stub_check_send: %u frames sent from %s\n", frames, bin_path);
    fflush(stdout);

    /* EXECLOG を受ける (pc_send.c と同じ判定) */
    FILE * lf = NULL;
    if (NULL != execlog_out)
    {
        lf = fopen(execlog_out, "wb");
        if (NULL == lf)
        {
            fprintf(stderr, "cannot open %s\n", execlog_out);
            return 2;
        }
    }
    static uint8_t dg[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD + 64];
    uint32_t recs = 0, dgrams = 0;
    uint32_t expect_start = 0;
    int gap = 0, terminated = 0;
    uint32_t declared_total = 0;
    for (;;)
    {
        int n = udp_recv_frame(&g_udp, dg, sizeof(dg), dgrams ? 500 : 15000);
        if (n <= 0) break;
        if (n >= 13 && dg[2] == SEQ_TYPE_EXECLOG)
        {
            uint32_t start = seq_get_u32(dg + 5);
            uint16_t cnt = seq_get_u16(dg + 5 + 4);
            if (NULL != lf) fwrite(dg, 1, (size_t) n, lf);
            dgrams++;
            if (cnt == 0)
            {
                terminated = 1;
                declared_total = start;
                break;
            }
            if (start != expect_start) gap = 1;
            expect_start = start + cnt;
            recs += cnt;
        }
    }
    if (NULL != lf) fclose(lf);
    int complete = terminated && !gap && recs == declared_total;
    printf("stub_check_send: execlog: %u records, completed=%s\n",
           recs, complete ? "True" : "False");
    udp_close(&g_udp);
    return complete ? 0 : 2;
}
