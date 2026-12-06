/*
 * seq_run.h - 確定したイベント表を fw-engine で実行する共通手順
 *
 * ホスト模擬バックエンド（32ビットカウンタ、相手の読取レート
 * 可変）を使い、fw-engine/test_scan_large.c の基準ランと同一の
 * 手順（advance 10µs 刻み、late_tol=200、arm_lead=2000）で回す。
 * 実機では RA8D バックエンドに差し替わる部分であり、ここは
 * ホスト統合試験専用の実行役。
 */
#ifndef SEQ_RUN_H
#define SEQ_RUN_H

#include "table_builder.h"
#include "../fw-engine/backend_host.h"

typedef struct {
    uint32_t presents, ok, late, contention, other, underrun;
    int64_t  max_delay;
    uint64_t served;      /* 相手に読まれた総語数 */
    int      all_done;
    uint64_t end_t;
    uint32_t log_count;
    uint32_t validate_errors;
} seq_run_metrics_t;

typedef struct {
    engine_t * eng;
    host_backend_t hb;
    seq_run_metrics_t m;
} seq_runner_t;

/* 0=実行まで完了（結果は m）。負数=構築・検証の失敗。 */
int seq_runner_exec(seq_runner_t * r, tb_t * tb, double rate_words_per_us,
                    uint64_t t_limit);

#endif /* SEQ_RUN_H */
