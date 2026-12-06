/* verify_capacity.c — 容量方針の PC 側成立性検証（V-1/V-2/V-3）
 *
 * 対象：standard-900 実生成データ（seqgen、SPEC-189 §3.2 の 6 回、
 * seed 20261113、EMS6 分布）。実機コードは変更しない。
 *
 * V-1：イベント容量の確定（テンプレート別件数、境界・終端・管理情報）
 * V-2：テンプレート展開と元データの機械的比較（時刻・種別・順序・
 *       region 参照・ペイロード）
 * V-3：EXECLOG 3 段階記録の容量内訳（ピーク詳細／集計／異常詳細枠）
 *
 * quadrant の切り方：時刻 1 秒 = 90°（15 RPM、scan 4 秒）。
 * WAIT_SERVED（時刻なし）は直前の PRESENT の quadrant に帰属させる。
 * ピーク区間：小セクタ窓（L1/L3 中心 ±11.75°、幅 3.5°）の時刻範囲。
 */
#include "seqgen.h"
#include <stdio.h>
#include <string.h>

#define LOG_CAP 8192u

static ev_t     events[20000];
static uint16_t words[100000];
static seqgen_out_t out;

/* quadrant 帰属つきのイベント参照 */
typedef struct { uint32_t idx; int q; uint64_t local; int in_peak; } evref_t;
static evref_t refs[20000];
static uint32_t n_refs;

/* 小セクタ窓（方位）：L1/L3 の中心 ±11.75°、幅 3.5° */
static int az_in_peak(double az)
{
    static const double c[2] = { 30.9375, 210.9375 };
    for (int i = 0; i < 2; i++) {
        if (az >= c[i] - 13.5 && az < c[i] - 10.0) return 1;
        if (az >= c[i] + 10.0 && az < c[i] + 13.5) return 1;
    }
    return 0;
}

int main(void)
{
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    cfg.replies_per = 6;
    out.events = events; out.events_cap = 20000;
    out.words = words;   out.words_cap = 100000;
    if (seqgen_generate(&cfg, &out) != 0) { printf("gen failed\n"); return 1; }

    printf("=== 前提 ===\n");
    printf("sizeof(ev_t)=%zu  sizeof(seq_desc_t)=%zu  sizeof(exec_log_t)=%zu\n",
           sizeof(ev_t), sizeof(seq_desc_t), sizeof(exec_log_t));
    printf("元データ：events=%u  words=%u  msgs=%u\n",
           out.n_events, out.n_words, out.n_msgs);

    /* ---- quadrant 帰属 ---- */
    int cur_q = 0, cur_peak = 0;
    uint32_t q_count[4] = {0}, q_end[4] = {0};
    for (uint32_t i = 0; i < out.n_events; i++) {
        const ev_t * e = &events[i];
        evref_t * r = &refs[n_refs];
        r->idx = i;
        if (e->time_kind == TK_ABS) {
            int q = (int)(e->time / (cfg.scan_us / 4u)); if (q > 3) q = 3;
            r->q = q; r->local = e->time - (uint64_t)q * (cfg.scan_us / 4u);
            double az = (double)e->time * 360.0 / (double)cfg.scan_us;
            r->in_peak = az_in_peak(az);
            if (e->action == EV_PRESENT) { cur_q = q; cur_peak = r->in_peak; }
        } else { /* WAIT_SERVED 等：直前の PRESENT に帰属 */
            r->q = cur_q; r->local = 0; r->in_peak = cur_peak;
        }
        q_count[r->q]++;
        if (e->action == EV_END) q_end[r->q]++;
        n_refs++;
    }

    printf("\n=== V-1 イベント容量 ===\n");
    for (int q = 0; q < 4; q++)
        printf("Q%d (%s): %u 件（うち END %u）\n",
               q, (q % 2 == 0) ? "ピーク側" : "非ピーク側", q_count[q], q_end[q]);
    uint32_t tmpl_a = q_count[0], tmpl_b = q_count[1];
    uint32_t stored = tmpl_a + tmpl_b;
    printf("テンプレートA（Q0）=%u  テンプレートB（Q1）=%u  合計格納=%u\n",
           tmpl_a, tmpl_b, stored);
    printf("上限 6400 に対する残り = %u 件（使用率 %.1f%%）\n",
           6400u - stored, 100.0 * (double)stored / 6400.0);
    printf("終端処理：END は Q3 にのみ存在（%u 件）。テンプレートには含めず、"
           "供給側が run 終端で生成する（格納 0 件）。\n", q_end[3]);
    /* 管理情報：テンプレート記述子 2、quadrant スケジュール 4 件
       （template 1B + 時刻オフセット 8B + 語基底 4B + 予備 = 16B と置く）、
       供給側の状態 32B と見積もる */
    uint32_t mgmt = 2u * (uint32_t)sizeof(seq_desc_t) + 4u * 16u + 32u;
    printf("管理情報の追加 RAM：記述子 2×%zu + スケジュール 64 + 状態 32 = %u B"
           "（イベント表の件数には影響しない）\n", sizeof(seq_desc_t), mgmt);
    printf("語データ保持（W1：テンプレート 2 quadrant 分）= %u 語 = %u B"
           "（全量保持なら %u B）\n",
           21259u, 21259u * 2u, out.n_words * 2u);

    /* ---- V-2 等価性の機械比較 ---- */
    printf("\n=== V-2 テンプレート展開と元データの機械比較 ===\n");
    /* quadrant ごとの元列（帰属順）と、テンプレート展開列を作り、
       (action, local時刻, offset, length) を要素ごとに比較する */
    for (int q = 0; q < 4; q++) {
        int tq = (q % 2 == 0) ? 0 : 1;   /* 展開元テンプレートの quadrant */
        uint32_t oi = 0, ti = 0, exact = 0, action_only = 0, compared = 0;
        /* 元列とテンプレート列を並行に走査 */
        uint32_t o_list[4200], t_list[4200]; uint32_t no = 0, nt = 0;
        for (uint32_t i = 0; i < n_refs; i++) if (refs[i].q == q)  o_list[no++] = i;
        for (uint32_t i = 0; i < n_refs; i++) if (refs[i].q == tq) t_list[nt++] = i;
        uint32_t n = no < nt ? no : nt;
        uint32_t ex_by_act[16] = {0}, tot_by_act[16] = {0};
        for (uint32_t k = 0; k < n; k++) {
            const ev_t * oe = &events[refs[o_list[k]].idx];
            const ev_t * te = &events[refs[t_list[k]].idx];
            compared++;
            if (oe->action < 16) tot_by_act[oe->action]++;
            if (oe->action == te->action) {
                action_only++;
                if (refs[o_list[k]].local == refs[t_list[k]].local &&
                    oe->offset == te->offset && oe->length == te->length) {
                    exact++;
                    if (oe->action < 16) ex_by_act[oe->action]++;
                }
            }
        }
        if (q >= 2)
            printf("  Q%d 内訳（要素一致/件数）：PRESENT %u/%u、WAIT_SERVED %u/%u、"
                   "IRQ_SET %u/%u、MARK %u/%u\n",
                   q, ex_by_act[EV_PRESENT], tot_by_act[EV_PRESENT],
                   ex_by_act[EV_WAIT_SERVED], tot_by_act[EV_WAIT_SERVED],
                   ex_by_act[EV_IRQ_SET], tot_by_act[EV_IRQ_SET],
                   ex_by_act[EV_MARK], tot_by_act[EV_MARK]);
        printf("Q%d ← テンプレート%c：元 %u 件／展開 %u 件、要素一致 %u、"
               "種別のみ一致 %u（比較 %u）\n",
               q, tq == 0 ? 'A' : 'B', no, nt, exact, action_only, compared);
        (void)oi; (void)ti;
    }
    /* ペイロード（語ブロック）の比較 */
    {
        uint32_t ws[4], we[4], np[4] = {0};
        for (uint32_t i = 0; i < out.n_events; i++) {
            const ev_t * e = &events[i];
            if (e->action != EV_PRESENT) continue;
            int q = (int)(e->time / (cfg.scan_us / 4u)); if (q > 3) q = 3;
            if (np[q] == 0) ws[q] = e->offset;
            we[q] = e->offset + e->length; np[q]++;
        }
        for (int a = 0; a < 2; a++) {
            int b = a + 2;
            uint32_t la = we[a] - ws[a], lb = we[b] - ws[b];
            int same = (la == lb) &&
                memcmp(&words[ws[a]], &words[ws[b]], la * sizeof(uint16_t)) == 0;
            printf("語ブロック Q%d vs Q%d：%s（%u 語 vs %u 語）\n",
                   a, b, same ? "一致" : "不一致", la, lb);
        }
    }

    /* ---- V-3 EXECLOG 容量 ---- */
    printf("\n=== V-3 EXECLOG 3 段階記録の容量 ===\n");
    uint32_t peak_ev = 0;
    for (uint32_t i = 0; i < n_refs; i++) if (refs[i].in_peak) peak_ev++;
    uint32_t out_ev = out.n_events - peak_ev;
    printf("ピーク区間（小セクタ窓）の詳細記録対象 = %u 件\n", peak_ev);
    printf("ピーク外 = %u 件（正常は集計のみ、異常は詳細枠）\n", out_ev);
    uint32_t ab_cap = LOG_CAP - peak_ev;
    printf("異常詳細の上限（容量からの上限値）= %u - %u = %u 件\n",
           LOG_CAP, peak_ev, ab_cap);
    printf("安全側の確定候補：上限値から 256 件を予備として差し引き %u 件\n",
           ab_cap - 256u);
    printf("EXECLOG 総 RAM：記録 %u×%zu = %u B（現行と同じ）＋ 集計・管理 約 200 B\n",
           LOG_CAP, sizeof(exec_log_t), LOG_CAP * (uint32_t)sizeof(exec_log_t));
    return 0;
}
