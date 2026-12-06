/*
 * bussim_native.h - BusSim ネイティブ DLL の C ABI
 *
 * 既存の C 資産（fw-engine、seqgen、seq_validate、転送層）を
 * C# から使うための薄いラッパ。既存コードの動作・ワイヤ
 * 形式・イベント形式は一切変更しない。ラッパは呼び出し
 * ごとに完結し、呼び出し間の状態を持たない。
 *
 * データの受け渡しはすべて呼び出し側のバッファで行う。
 * イベント記録は48バイト形式、実行記録は40バイト形式
 * （wire-record-spec の正本どおり）。
 *
 * 戻り値：0 = 成功、負数 = エラー
 *   BS_ERR_ARG (-1)      引数不正
 *   BS_ERR_CAPACITY (-2) 出力バッファ不足（所要量は out 参照）
 *   BS_ERR_GENERATE (-3) 生成器の失敗
 *   BS_ERR_BUILD (-4)    表の構築（CRC照合等）に失敗
 *   BS_ERR_RUN (-5)      エンジン構築・検証に失敗
 */
#ifndef BUSSIM_NATIVE_H
#define BUSSIM_NATIVE_H

#include <stdint.h>

#ifdef _WIN32
#  ifdef BUSSIM_BUILD
#    define BS_API __declspec(dllexport)
#  else
#    define BS_API __declspec(dllimport)
#  endif
#else
#  define BS_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define BS_REC_SIZE     48
#define BS_LOGREC_SIZE  40
#define BS_MAX_SEQS     8
#define BS_GEN_N_DESCS  3    /* 生成器は3シーケンスを返す */

#define BS_ERR_ARG      (-1)
#define BS_ERR_CAPACITY (-2)
#define BS_ERR_GENERATE (-3)
#define BS_ERR_BUILD    (-4)
#define BS_ERR_RUN      (-5)

/* シーケンス記述子（ワイヤの BEGIN 記述子と同内容） */
typedef struct {
    uint8_t  seq_id;
    uint8_t  arb_prio;
    uint32_t n_events;
    uint64_t budget_max_events;
    uint32_t progress_window;
} bs_desc_t;

/* 生成器の設定（seqgen_cfg_t と同内容。dist: 0=EMS6, 1=一様） */
typedef struct {
    uint32_t n_targets;
    uint32_t replies_per;
    uint32_t words_per_msg;
    uint32_t sweep_every;
    uint32_t scan_us;
    uint32_t spacing_us;
    uint32_t sector_period_us;
    uint32_t health_period_us;
    uint64_t seed;
    int32_t  dist;
} bs_gen_cfg_t;

/* 実行メトリクス（seq_run_metrics_t と同内容） */
typedef struct {
    uint32_t presents, ok, late, contention, other, underrun;
    int64_t  max_delay;
    uint64_t served;
    int32_t  all_done;
    uint64_t end_t;
    uint32_t log_count;
    uint32_t validate_errors;
} bs_metrics_t;

/* 検証の所見（vf_t と同内容） */
typedef struct {
    char     rule[8];
    int32_t  sev;          /* 0=ERROR 1=WARNING 2=INFO */
    uint32_t ev_index;
    char     detail[160];
} bs_finding_t;

/* 検証パラメータ（sv_input_t のうち表に依らない部分） */
typedef struct {
    uint32_t resident_event_cap;
    uint32_t stream_region_bytes;
    int32_t  streaming_supported;
    uint32_t stream_window_words;
    double   stream_rate_words_per_us;
    uint32_t profile_setup_us;
    uint32_t backend_min_interval_us;
    uint32_t arm_lead_us;
    double   peer_rate_words_per_us;
    uint32_t peer_response_delay_us;
    uint32_t step_us;
    uint32_t late_tol_us;
    uint32_t scan_us;
} bs_val_params_t;

/* 検証サマリ（sv_summary_t と同内容） */
typedef struct {
    uint32_t n_errors;
    uint32_t n_warnings;
    int32_t  model_valid;
    uint32_t model_max_queue;
    int64_t  model_max_delay;
    uint32_t model_late_count;
    uint64_t model_total_wait;
} bs_val_summary_t;

/* ABI 版（0x00010000 = 1.0） */
BS_API uint32_t bs_abi_version(void);

/* 標準の検証パラメータ（段階4の基準条件）を返す */
BS_API void bs_default_val_params(bs_val_params_t * params);

/* CRC（C# 側の実装との照合用にも使える） */
BS_API uint16_t bs_crc16(const uint8_t * data, uint32_t len);
BS_API uint32_t bs_crc32(const uint8_t * data, uint32_t len);

/*
 * シナリオ生成。records_out には48バイト記録の列、
 * words_out には領域0の語列が入る。descs_out には
 * BS_GEN_N_DESCS 件の記述子が入る。バッファが NULL の
 * ときは所要量（*n_events, *n_words, CRC）だけを返す。
 * CRC はバッファの有無によらず常に計算して返す。
 */
BS_API int32_t bs_generate(const bs_gen_cfg_t * cfg,
                           uint8_t * records_out, uint32_t records_cap_bytes,
                           uint16_t * words_out, uint32_t words_cap,
                           bs_desc_t * descs_out,
                           uint32_t * n_events, uint32_t * n_words,
                           uint32_t * table_crc32, uint32_t * data_crc32);

/*
 * 表の実行（ホスト模擬）。records は全シーケンス分を
 * 記述子の区画順に連結した48バイト記録列。領域は
 * 単一（region_id, generation, words）とする。
 * 内部で転送層（table_builder）を通して CRC 照合まで
 * 行うため、不正な表は実行されない。
 * log_out には40バイト実行記録の列が入る（NULL 可。
 * その場合もメトリクスは返る）。
 */
BS_API int32_t bs_run(const uint8_t * records,
                      const bs_desc_t * descs, uint32_t n_descs,
                      const uint16_t * words, uint32_t n_words,
                      uint16_t region_id, uint32_t generation,
                      double rate_words_per_us, uint64_t t_limit,
                      uint8_t * log_out, uint32_t log_cap_bytes,
                      bs_metrics_t * metrics);

/*
 * 静的検証。戻り値は所見の総数（out_cap を超えた分も
 * 数える）。負数は引数不正。
 */
BS_API int32_t bs_validate(const uint8_t * records,
                           const bs_desc_t * descs, uint32_t n_descs,
                           uint32_t total_words,
                           const bs_val_params_t * params,
                           bs_finding_t * out, uint32_t out_cap,
                           bs_val_summary_t * summary);

/* BUS-16 標準バインディングのロード時検証（V-205） */
BS_API int32_t bs_check_ssr_bindings(bs_finding_t * out, uint32_t out_cap,
                                     bs_val_summary_t * summary);

#ifdef __cplusplus
}
#endif

#endif /* BUSSIM_NATIVE_H */
