/*
 * seqgen.h - シーケンス生成器（PC側・共通部品）
 *
 * EMS Model A §6 の配置を正本とする単一の生成器。
 * 第1世代 Python アプリの生成器（F-03：小ピークを全セクタに
 * 置く不一致）は持ち込んでいない。
 *
 * 生成物は3シーケンス（供給・セクタ・健全性）と領域0の語列。
 * 語の内容は packet-definition.md 案A：
 *   D0 = 種別ニブル<<12 | 種別ごとの12ビット通し番号
 *   D1 = 送信カウンタ下位（全種別共通、メッセージ単位）
 *   D2 = 送信カウンタ上位
 *   D3..D6 = チェック用増分パターン（カウンタ + 1..4）
 * スイープは sweep_every 通ごとに1通（0で無効）。
 */
#ifndef SEQGEN_H
#define SEQGEN_H

#include "../fw-engine/engine.h"

typedef enum {
    SEQGEN_EMS6 = 0,    /* §6：大225×4＋小ピーク43×2（L1/L3） */
    SEQGEN_UNIFORM = 1  /* 一様配置（ピークなし） */
} seqgen_dist_t;

typedef struct {
    uint32_t n_targets;        /* 機数（EMS6では900固定の内訳になる） */
    uint32_t replies_per;      /* 1機あたりのリプライ数（既定6。SPEC-189 §3.2 に拠る） */
    uint32_t words_per_msg;    /* 1通の語数（既定7） */
    uint32_t sweep_every;      /* スイープ頻度（8＝8通に1通、0＝なし） */
    uint32_t scan_us;          /* 1スキャン（既定4,000,000 = 15RPM） */
    uint32_t spacing_us;       /* 同一機の通間隔（既定60） */
    uint32_t sector_period_us; /* セクタ IRQ 周期（既定 scan/64） */
    uint32_t health_period_us; /* 健全性 MARK 周期（既定500,000） */
    uint64_t seed;             /* 配置乱数のシード */
    seqgen_dist_t dist;
    uint32_t flood;            /* 1＝フラッド試験：同一メッセージ集合を
                                  flood_cycle_us 間隔で連続投入する。
                                  通常の能力評価とは区別すること */
    uint32_t flood_cycle_us;   /* フラッド投入間隔（既定50µs＝バス
                                  サイクル50µs基準） */
} seqgen_cfg_t;

void seqgen_default_cfg(seqgen_cfg_t * cfg);  /* 900件・§6・標準条件 */

/* 生成先（呼び出し側が確保する） */
typedef struct {
    seq_desc_t descs[3];
    ev_t * events;         /* 全シーケンス分を連結（記述子順） */
    uint32_t events_cap;
    uint16_t * words;      /* 領域0の語列 */
    uint32_t words_cap;
    /* 結果 */
    uint32_t n_events;
    uint32_t n_msgs;
    uint32_t n_words;
} seqgen_out_t;

/* 0=成功。負数=容量不足等。配置は決定的（同一 cfg で同一結果）。 */
int seqgen_generate(const seqgen_cfg_t * cfg, seqgen_out_t * out);

#endif /* SEQGEN_H */
