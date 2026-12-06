/*
 * log_analyze.c - EXECLOG（0x36）のPC側解析
 *
 * 実行記録から次を抽出する：
 *  - 数量関係（動作種別ごとの件数、提示の結果内訳）
 *  - 期限超過（RES_LATE の PRESENT）の個別記録と発生位置
 *  - 各超過の前後の集中度（3.5°窓／5.625°窓の到着数）
 *  - 直列サービス（50µs/通）で再構成した待ち行列の深さと
 *    バックログ（提示済み−供給完了）のピーク
 *
 * バックログは実行記録からの再構成であり、既設システムの
 * FIFO 占有量そのものではない（別指標として扱う）。
 *
 * 時刻の読み分け：本ツールの scheduled／executed は模擬装置
 * （フィーダ）自身の予定・実行時刻であり、DUT がバス上の
 * データを実際に受信・処理した証拠ではない。DUT 側の観測は
 * 別手段（バス応答・HC・DWT 等）で得る。
 *
 * 入力の健全性（2026-11-19 追加）：フレーム長は読込み前に
 * 上限検査し、EXECLOG の件数とペイロード長の整合も検査する。
 * 提示の予定・実行時刻が単調でない記録は、順序依存の集計が
 * 誤値になるため、数値を出さずエラーで終了する。
 *
 * 使い方： log_analyze execlog.bin [service_us=50] [scan_us=4000000]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "seq_codec.h"

/* 記録配列は可変長（2026-11-19 修正）。以前は固定 16,384 件で、
 * 読込み側が無言で打ち切り、提示側は 8,192 件の固定配列を
 * 無検査で超過し得た（長時間ランでは解析結果が黙って壊れる）。
 * 現在は必要に応じて拡張し、確保失敗時はエラーで終了する。
 * 部分的な記録を「解析できた」ように見せることはしない。 */
static exec_log_t * logs;
static uint32_t n_logs;
static uint32_t cap_logs;

static int logs_reserve(uint32_t need)
{
    if (need <= cap_logs) return 0;
    uint32_t nc = cap_logs ? cap_logs : 16384u;
    while (nc < need) nc *= 2u;
    exec_log_t * p = (exec_log_t *)realloc(logs, (size_t)nc * sizeof(exec_log_t));
    if (p == NULL) return -1;
    logs = p;
    cap_logs = nc;
    return 0;
}

static int load_execlog(const char * path)
{
    FILE * f = fopen(path, "rb");
    if (f == NULL) return -1;
    static uint8_t buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    for (;;) {
        uint8_t head[5];
        size_t n = fread(head, 1, 5, f);
        if (n == 0) break;
        if (n < 5) { fclose(f); return -2; }
        uint32_t plen = seq_get_u16(head + 3);
        /* フレーム長の上限検査（読込み前）：plen はファイル由来で
         * 最大 65535 になり得る。固定長 buf へ読む前に弾く */
        if (plen > SEQ_MAX_PAYLOAD) { fclose(f); return -6; }
        memcpy(buf, head, 5);
        if (fread(buf + 5, 1, plen + 2u, f) < plen + 2u) {
            fclose(f);
            return -3;
        }
        uint8_t type; const uint8_t * p; uint32_t pl, cons;
        if (seq_frame_parse(buf, plen + SEQ_FRAME_OVERHEAD,
                            &type, &p, &pl, &cons) != SEQ_OK)
            return -4;
        if (type != SEQ_TYPE_EXECLOG) continue;
        /* EXECLOG の件数とペイロード長の整合検査 */
        if (pl < 6u) { fclose(f); return -7; }
        uint32_t cnt = seq_get_u16(p + 4);
        if (pl != 6u + cnt * SEQ_LOGREC_SIZE) { fclose(f); return -7; }
        if (logs_reserve(n_logs + cnt) != 0) { fclose(f); return -5; }
        for (uint32_t i = 0; i < cnt; i++)
            seq_logrec_unpack(p + 6 + i * SEQ_LOGREC_SIZE, &logs[n_logs++]);
    }
    fclose(f);
    return 0;
}

int main(int argc, char ** argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: log_analyze execlog.bin [service_us] [scan_us]\n");
        return 2;
    }
    uint32_t service_us = (argc > 2) ? (uint32_t)strtoul(argv[2], NULL, 0) : 50;
    uint32_t scan_us = (argc > 3) ? (uint32_t)strtoul(argv[3], NULL, 0) : 4000000;
    int lrc = load_execlog(argv[1]);
    if (lrc != 0) {
        fprintf(stderr, "cannot read execlog %s (error %d: %s)\n", argv[1],
                lrc,
                lrc == -6 ? "frame length exceeds SEQ_MAX_PAYLOAD" :
                lrc == -7 ? "EXECLOG count/payload length mismatch" :
                            "read/parse failure");
        return 2;
    }

    /* フィーダ提示だけを予定時刻順に取り出す（ログ順＝実行順）。
     * 提示数は記録数以下なので、記録数分を確保すれば足りる */
    exec_log_t * pr = (exec_log_t *)malloc(
        sizeof(exec_log_t) * (n_logs ? n_logs : 1u));
    uint64_t * completion = (uint64_t *)malloc(
        sizeof(uint64_t) * (n_logs ? n_logs : 1u));
    if (pr == NULL || completion == NULL) {
        fprintf(stderr, "out of memory (%u records)\n", n_logs);
        return 2;
    }
    uint32_t np = 0;
    uint32_t by_action[16] = { 0 };
    uint32_t late_idx[64];
    uint32_t n_late = 0;      /* 詳細表示用（上限64件） */
    uint32_t n_late_total = 0;
    for (uint32_t i = 0; i < n_logs; i++) {
        if (logs[i].action < 16) by_action[logs[i].action]++;
        if (logs[i].action == EV_PRESENT) {
            if (logs[i].result == RES_LATE) {
                n_late_total++;
                if (n_late < 64) late_idx[n_late++] = np;
            }
            pr[np++] = logs[i];
        }
    }
    /* 順序の前提チェック（2026-11-19）：窓・密度・バックログの
     * 各計算は「提示が予定時刻順に記録されている」ことを前提に
     * する。破れていれば順序依存の集計は誤値になるため、数値を
     * 一切出さずエラーで終了する（能力評価に使わせない） */
    for (uint32_t i = 1; i < np; i++) {
        if (pr[i].scheduled < pr[i - 1].scheduled ||
            pr[i].executed < pr[i - 1].executed) {
            fprintf(stderr, "error: presents are not in scheduled/"
                    "executed order in the log (index %u); order-"
                    "dependent figures would be invalid - aborting "
                    "without metrics\n", i);
            free(pr);
            free(completion);
            return 2;
        }
    }

    printf("== %s ==\n", argv[1]);
    printf("records=%u presents=%u irq_set=%u wait_served=%u mark=%u end=%u late=%u\n",
           n_logs, by_action[EV_PRESENT], by_action[EV_IRQ_SET],
           by_action[EV_WAIT_SERVED], by_action[EV_MARK], by_action[EV_END],
           n_late_total);
    printf("note: scheduled/executed are simulator-side feeder times; "
           "DUT bus reception is observed separately\n");

    /* 直列サービスの完了時刻列（待ち行列の再構成に使う） */
    uint64_t prev = 0;
    for (uint32_t i = 0; i < np; i++) {
        uint64_t start = pr[i].executed > prev ? pr[i].executed : prev;
        completion[i] = start + service_us;
        prev = completion[i];
    }
    /* 到着バックログ：予定時刻が来たのにまだ開始していない件数。
     * 提示側の滞留であり、既設 FIFO の占有量とは別指標 */
    uint32_t peak_arrival_backlog = 0;
    int64_t max_delay_all = 0;
    for (uint32_t i = 0; i < np; i++) {
        if (pr[i].delay > max_delay_all) max_delay_all = pr[i].delay;
        uint32_t bl = 0;
        for (uint32_t j = 0; j <= i; j++)
            if (pr[j].executed > pr[i].scheduled) bl++;
        if (bl > peak_arrival_backlog) peak_arrival_backlog = bl;
    }
    printf("peak arrival backlog (scheduled-not-started) = %u msgs, "
           "max delay = %lld us\n", peak_arrival_backlog,
           (long long)max_delay_all);

    /* 短窓の最大到着密度（3.5°窓 = scan*3.5/360 µs） */
    uint32_t win = (uint32_t)((uint64_t)scan_us * 35u / 3600u);
    uint32_t maxdens = 0;
    uint32_t best_i = 0;
    for (uint32_t i = 0; i < np; i++) {
        uint32_t c = 0;
        for (uint32_t j = i; j < np && pr[j].scheduled < pr[i].scheduled + win; j++)
            c++;
        if (c > maxdens) { maxdens = c; best_i = i; }
    }
    printf("max arrivals in any 3.5deg window = %u msgs (window %u us)\n",
           maxdens, win);

    /* 実行時刻ベースの窓到着数（2026-11-19 追加）：予定密度だけ
     * では「実際にその集中で供給されたか」は言えないため、
     * 模擬装置が実際に提示した時刻での集中度も併記する。
     * executed は模擬装置が PRESENT を実行した時刻であり、
     * DUT がバス上のデータを受信・処理した証拠ではない */
    {
        uint32_t maxdens_ex = 0;
        for (uint32_t i = 0; i < np; i++) {
            uint32_t c = 0;
            for (uint32_t j = i; j < np &&
                     pr[j].executed < pr[i].executed + win; j++)
                c++;
            if (c > maxdens_ex) maxdens_ex = c;
        }
        printf("max arrivals (executed by simulator) in any 3.5deg "
               "window = %u msgs (feeder presentation times, not DUT "
               "reception)\n", maxdens_ex);
    }

    /* ピーク窓（最大密度の3.5°窓）の中の滞留と、窓後の排出。
     * 試験仕様書のピーク窓確認項目が求める2量（2026-11-19 追加）：
     * 窓内の到着バックログ最大値と、窓を抜けた後の排出完了時間。
     * バックログの定義は全体の到着バックログと同じ
     * （予定時刻が来たのにまだ開始していない件数）。
     * 排出は直列サービス再構成 completion[] で測る。 */
    if (np > 0) {
        uint64_t ws = pr[best_i].scheduled;
        uint64_t we = ws + win;
        uint32_t b = best_i;
        while (b < np && pr[b].scheduled < we) b++;
        /* 窓開始時点で未開始だった窓前提示の実行時刻を集める */
        uint32_t npend = 0;
        for (uint32_t j = 0; j < best_i; j++)
            if (pr[j].executed > ws) npend++;
        uint64_t * pend = (uint64_t *)malloc(
            sizeof(uint64_t) * (npend ? npend : 1u));
        if (pend == NULL) {
            fprintf(stderr, "out of memory (window analysis)\n");
            return 2;
        }
        uint32_t w = 0;
        for (uint32_t j = 0; j < best_i; j++)
            if (pr[j].executed > ws) pend[w++] = pr[j].executed;
        /* 窓内の各到着時点でバックログを数える */
        uint32_t win_backlog_max = 0;
        for (uint32_t k = best_i; k < b; k++) {
            uint64_t t = pr[k].scheduled;
            uint32_t bl = 0;
            for (uint32_t j = 0; j < npend; j++)
                if (pend[j] > t) bl++;
            for (uint32_t j = best_i; j < b && pr[j].scheduled <= t; j++)
                if (pr[j].executed > t) bl++;
            if (bl > win_backlog_max) win_backlog_max = bl;
        }
        free(pend);
        /* 窓内到着分の排出完了（直列再構成の完了時刻の最大） */
        uint64_t drain_done = 0;
        for (uint32_t j = best_i; j < b; j++)
            if (completion[j] > drain_done) drain_done = completion[j];
        int64_t drain_after = (int64_t)drain_done - (int64_t)we;
        if (drain_after < 0) drain_after = 0;
        printf("peak window: start=%llu us (az %.2f deg), arrivals=%u\n",
               (unsigned long long)ws,
               (double)ws * 360.0 / (double)scan_us, b - best_i);
        printf("  backlog max in window = %u msgs, "
               "drain completes %lld us after window end "
               "(at %llu us)\n",
               win_backlog_max, (long long)drain_after,
               (unsigned long long)drain_done);
    }

    /* 期限超過の個別分析 */
    for (uint32_t li = 0; li < n_late; li++) {
        uint32_t i = late_idx[li];
        const exec_log_t * L = &pr[i];
        double az = (double)L->scheduled * 360.0 / (double)scan_us;
        uint32_t batch = (uint32_t)(L->scheduled / (scan_us / 64u));
        uint32_t in35 = 0, in5625 = 0;
        for (uint32_t j = 0; j < np; j++) {
            if (pr[j].scheduled < L->scheduled &&
                L->scheduled - pr[j].scheduled < win) in35++;
            if (pr[j].scheduled < L->scheduled &&
                L->scheduled - pr[j].scheduled < scan_us / 64u) in5625++;
        }
        /* 予定時刻の時点で前に詰まっていた件数と、その排出予測 */
        uint32_t queued = 0;
        for (uint32_t j = 0; j < i; j++)
            if (completion[j] > L->scheduled) queued++;
        int64_t predicted = (i > 0)
            ? (int64_t)completion[i - 1] - (int64_t)L->scheduled : 0;
        if (predicted < 0) predicted = 0;
        printf("\nLATE #%u: ev_id=%u msg_index=%u sched=%llu exec=%llu "
               "delay=%lld us\n",
               li + 1, L->ev_id, L->ev_id - 10000u,
               (unsigned long long)L->scheduled,
               (unsigned long long)L->executed, (long long)L->delay);
        printf("  azimuth=%.2f deg, 5.625deg-batch=%u, arrivals before: "
               "3.5deg-window=%u, 5.625deg-window=%u\n",
               az, batch, in35, in5625);
        printf("  queue at sched time=%u msgs, drain-predicted wait=%lld us, "
               "actual delay=%lld us\n",
               queued, (long long)predicted, (long long)L->delay);
        printf("  context (prev 5 presents):\n");
        uint32_t from = (i >= 5) ? i - 5 : 0;
        for (uint32_t j = from; j <= i && j < np; j++) {
            printf("    msg %u sched=%llu exec=%llu delay=%lld%s\n",
                   pr[j].ev_id - 10000u,
                   (unsigned long long)pr[j].scheduled,
                   (unsigned long long)pr[j].executed,
                   (long long)pr[j].delay,
                   (j == i) ? "  <- LATE" : "");
        }
    }
    if (n_late == 0)
        printf("\nno late presents.\n");
    free(pr);
    free(completion);
    free(logs);
    return 0;
}
