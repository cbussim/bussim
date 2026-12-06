/*
 * rx_stub.c -- RA8P レシーバの RA8D 内スタブスレッド
 *
 * 別スレッドとして常駐し、有効化されたら（g_rx_stub_enable、
 * 既定は無効。デバッガで 1 を書く）提示をバス I/O 経由で
 * 1語ずつ取り込む（backend_ra8d_stub_take：データピンの
 * 現在値を読み、RD 解除エッジと同じ進行で次語へ進める）。
 * 待ち方は実機に合わせる：FLAG（P509）の変化を ICU IRQ2 で
 * 受け、コールバックの中で提示中の語を取り込む（実機が
 * IRQ でデータの到着を知り、バスを読む形と同じ）。
 * 取り込んだ語は RA8P 本体と同じ検証コア（recv_core、
 * bus_master_ra8p.c と同じ初期化・検証フラグ）へ通し、集計を
 * g_rx_stub_stats へ公開する（デバッガで提示側カウンタと
 * 突き合わせるためのもの）。
 * 取り込みの速さは実対抗のバス速度とは一致しない。本スタブの
 * 目的は語数・通し番号・欠落の照合であり、タイミングの
 * 検証は実対抗で行う。
 */
#include "rx_stub.h"

#include "FreeRTOS.h"
#include "task.h"

#include "../fw-ra8d-backend/backend_ra8d.h"
#include "hal_data.h"   /* FSP生成：g_ext_irq_notify 等 */
#include "iodefine.h"   /* R_PORT5 レジスタ */
#include "../fw-ra8p-receiver/busmock_params.h"

/* スタックとコア状態は DTCM へ置く。RAM は FreeRTOS ヒープで
 * ほぼ満杯であり、hal_entry.c の自律提示バッファと同じ配置に
 * しないとリンク時に RAM を超過する（2026-12-05 実測） */
rx_core_t  g_rx_stub_core  __attribute__((section(".dtcm_bss"), aligned(8)));
rx_stats_t g_rx_stub_stats __attribute__((section(".dtcm_bss"), aligned(8)));
volatile uint32_t g_rx_stub_taken;

/* 有効／無効フラグ。既定は 0（無効）。デバッガで止めて 1 を書くと
 * 取り込みを始め、0 に戻すと取り込みをやめる。無効の間は
 * backend_ra8d_stub_take を呼ばないので、提示は進まない。 */
volatile uint32_t g_rx_stub_enable = 0u;

static StackType_t  s_stub_stack[1024]
    __attribute__((section(".dtcm_bss"), aligned(8)));
static StaticTask_t s_stub_tcb;
static TaskHandle_t s_stub_task_handle;

/* notify_irq_callback が呼ばれた回数（証跡） */
volatile uint32_t g_rx_stub_irq_count;

/* 証跡：取り込んだ語の列（先頭32語） */
volatile uint16_t g_rx_stub_words[32];
volatile uint32_t g_rx_stub_words_n;

/* コールバック入場記録（直近8件のリング） */
typedef struct
{
    uint32_t seq;         /* その時点の irq_count */
    uint32_t flag_level;  /* 入場時の FLAG ピンレベル（PIDR bit9） */
    int      serving;
    uint32_t idx;
    int      driving;
    uint16_t sample;      /* 入場時のバスサンプル */
    uint32_t taken;       /* 予備（取り込みはタスク側） */
} rx_stub_trace_t;
volatile rx_stub_trace_t g_rx_stub_trace[8];
volatile uint32_t        g_rx_stub_trace_n;

/* FLAG（P509＝NOTIFY）の変化で呼ばれる割込みコールバック。
 * 実機では、FPGA がデータを置いて IRQ を上げ、MPU はその
 * 割込みを受けてバスを読む。スタブも同じ形にする：割込みは
 * 受信タスクへの通知だけを行い、取り込みはタスク側が駆動の
 * 開始を確認してから行う。
 * 有効化されていない間は、提示へ触れない（相手側の読みを
 * 妨げない）。 */
void notify_irq_callback(external_irq_callback_args_t * p_args)
{
    (void) p_args;
    g_rx_stub_irq_count++;
    rx_stub_trace_t * tr =
        (rx_stub_trace_t *) &g_rx_stub_trace[g_rx_stub_trace_n & 7u];
    tr->seq = g_rx_stub_irq_count;
    tr->flag_level = (R_PORT5->PIDR >> 9) & 1u;
    backend_ra8d_debug_state((int *) &tr->serving,
                             (uint32_t *) &tr->idx,
                             (int *) &tr->driving);
    tr->sample = backend_ra8d_sample_data();
    tr->taken = 0;
    g_rx_stub_trace_n++;

    if (0u == g_rx_stub_enable)
    {
        return;
    }
    /* FLAG（P509）が有効レベル（Low）の間だけ取り込む。完了時の
     * 解除エッジでは取り込まない（提示は終わっている） */
    if (0u != tr->flag_level)
    {
        return;
    }
    /* ここでは取り込まない。宣言（FLAG）の時点ではデータは
     * まだ駆動されておらず、駆動はバックエンド側の確認手順の
     * 後に続く。割込みの中で待つと、その手順自体を止めて
     * しまう。受信タスクへ通知だけ渡し、取り込みはタスク側で
     * 行う（受信機本体が割込み→作業スレッドで受ける形と同じ） */
    if (NULL != s_stub_task_handle)
    {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(s_stub_task_handle, &hpw);
        portYIELD_FROM_ISR(hpw);
    }
}

static void rx_stub_task(void * pv)
{
    (void) pv;
    busmock_params_t params;
    busmock_params_init_defaults(&params);
    /* 検証は種別ごとの通し番号照合（rx_check_seq、常時有効）を
     * 用いる。カウンタ照合（COUNTER_CHECK）は語1・語2を通し
     * カウンタとみなす検査で、固定パターン表（AUTO_SEQ）では
     * 語1・語2がパターン値のため対象外とする */
    rx_core_init(&g_rx_stub_core, &params, 0u);
    rx_stats_snapshot(&g_rx_stub_core, &g_rx_stub_stats);

    /* FLAG の割込み（ICU IRQ2）を開く。以後の受信は
     * notify_irq_callback からの通知で起きて行う */
    (void) R_ICU_ExternalIrqOpen(&g_ext_irq_notify_ctrl,
                                 &g_ext_irq_notify_cfg);
    (void) R_ICU_ExternalIrqEnable(&g_ext_irq_notify_ctrl);

    for (;;)
    {
        /* 有効化されたら読み手をスタブだけにする（RD では
         * 進めない）。無効の間は従来どおり RD で進む */
        backend_ra8d_set_stub_mode(0u != g_rx_stub_enable);

        /* 割込みからの通知を待つ。100 ms で起きて有効フラグの
         * 反映を続ける */
        if (0u == ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100U)))
        {
            continue;
        }
        if (0u == g_rx_stub_enable)
        {
            continue;
        }

        /* データの駆動が始まるまで待つ（宣言と駆動の間には
         * バックエンドの確認手順がある）。提示側のタスクが
         * 進めるよう、待ちは譲りながら行う */
        {
            int      sv = 0;
            int      dv = 0;
            uint32_t ix = 0;
            unsigned spin = 0;
            for (;;)
            {
                backend_ra8d_debug_state(&sv, &ix, &dv);
                if ((0 == sv) || (0 != dv))
                {
                    break;
                }
                if (++spin >= 2000u)
                {
                    break;
                }
                taskYIELD();
            }
            if ((0 == sv) || (0 == dv))
            {
                continue;
            }
        }

        /* 提示中の語を取り切る */
        {
            uint16_t word;
            unsigned guard = 0;
            while ((guard++ < 64u) && backend_ra8d_stub_take(&word))
            {
                uint16_t msg[BUSMOCK_MSG_WORDS];
                if (g_rx_stub_words_n < 32u)
                {
                    g_rx_stub_words[g_rx_stub_words_n] = word;
                }
                g_rx_stub_words_n++;
                g_rx_stub_taken++;
                if (rx_asm_feed_word(&g_rx_stub_core, word, msg))
                {
                    rx_verify_message(&g_rx_stub_core, msg);
                }
            }
            rx_stats_snapshot(&g_rx_stub_core, &g_rx_stub_stats);
            g_rx_stub_stats.words_read = g_rx_stub_taken;
        }
    }
}

void rx_stub_create(void)
{
    s_stub_task_handle = xTaskCreateStatic(rx_stub_task, "rx_stub",
                                           1024U, NULL, 2U,
                                           s_stub_stack, &s_stub_tcb);
}
