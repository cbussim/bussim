/*
 * test_bussim.c - C ABI ラッパの照合試験（ホスト）
 *
 * 既存の基準値と一致することを確認する：
 *  - 生成（標準900）：6,213件／21,259語、表・データCRCは
 *    転送層の保存済み基準と一致
 *  - 実行（レート0.14）：適時3,030／遅延7／最大264µs／
 *    読取21,259語（large-scan の基準ランと同一）
 *  - 検証（基準条件）：エラー0、V-308 モデルが実行と一致
 *  - バインディング：エラー0、警告は未確認2件のみ
 *  - CRC 検証値
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bussim_native.h"

static int fails;
#define CHECK(cond, msg) do { \
    if (cond) printf("PASS: %s\n", msg); \
    else { printf("FAIL: %s\n", msg); fails++; } \
} while (0)

int main(void)
{
    CHECK(bs_abi_version() == 0x00010000u, "abi version");
    const uint8_t * s = (const uint8_t *)"123456789";
    CHECK(bs_crc16(s, 9) == 0x29B1, "crc16 check value");
    CHECK(bs_crc32(s, 9) == 0xCBF43926u, "crc32 check value");

    /* ---- 生成（標準900） ---- */
    bs_gen_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.n_targets = 900; cfg.replies_per = 3; cfg.words_per_msg = 7;
    cfg.sweep_every = 8; cfg.scan_us = 4000000; cfg.spacing_us = 60;
    cfg.sector_period_us = 62500; cfg.health_period_us = 500000;
    cfg.seed = 20261113; cfg.dist = 0;
    uint32_t ne = 0, nw = 0, tcrc = 0, dcrc = 0;
    bs_desc_t descs[BS_GEN_N_DESCS];
    int32_t rc = bs_generate(&cfg, NULL, 0, NULL, 0, descs, &ne, &nw,
                             &tcrc, &dcrc);
    CHECK(rc == 0, "generate sizing call");
    CHECK(ne == 6213 && nw == 21259, "generate counts 6213/21259");
    CHECK(tcrc == 0x409117eau && dcrc == 0xd8bc5957u,
          "generate CRCs match transfer baseline");

    uint8_t * records = (uint8_t *)malloc((size_t)ne * BS_REC_SIZE);
    uint16_t * words = (uint16_t *)malloc((size_t)nw * 2);
    rc = bs_generate(&cfg, records, ne * BS_REC_SIZE, words, nw,
                     descs, &ne, &nw, &tcrc, &dcrc);
    CHECK(rc == 0, "generate fill call");
    rc = bs_generate(&cfg, records, 100, words, nw, descs, &ne, &nw,
                     &tcrc, &dcrc);
    CHECK(rc == BS_ERR_CAPACITY, "generate small buffer -> capacity error");

    /* ---- 実行 ---- */
    bs_metrics_t m;
    uint8_t * log = (uint8_t *)malloc((size_t)ne * BS_LOGREC_SIZE);
    rc = bs_run(records, descs, BS_GEN_N_DESCS, words, nw, 0, 1,
                0.14, 6000000, log, ne * BS_LOGREC_SIZE, &m);
    CHECK(rc == 0, "run ok");
    CHECK(m.presents == 3037 && m.ok == 3030 && m.late == 7 &&
          m.max_delay == 264 && m.served == 21259 && m.log_count == 6213,
          "run metrics match large-scan baseline");
    /* 破損した表は構築段階で拒否される */
    records[100] ^= 0xFF;
    rc = bs_run(records, descs, BS_GEN_N_DESCS, words, nw, 0, 1,
                0.14, 6000000, log, ne * BS_LOGREC_SIZE, &m);
    CHECK(rc == BS_ERR_BUILD, "corrupted table -> build error, not executed");
    records[100] ^= 0xFF;

    /* ---- 検証 ---- */
    bs_val_params_t vp;
    bs_default_val_params(&vp);
    bs_finding_t finds[64];
    bs_val_summary_t sum;
    int32_t nf = bs_validate(records, descs, BS_GEN_N_DESCS, nw, &vp,
                             finds, 64, &sum);
    CHECK(nf >= 0 && sum.n_errors == 0, "validate standard: no errors");
    CHECK(sum.model_valid && sum.model_late_count == 7 &&
          sum.model_max_delay == 264 && sum.model_max_queue == 6,
          "validate V-308 model matches execution");
    vp.peer_rate_words_per_us = 0.0;
    nf = bs_validate(records, descs, BS_GEN_N_DESCS, nw, &vp,
                     finds, 64, &sum);
    int invalid_found = 0;
    for (int32_t i = 0; i < nf && i < 64; i++)
        if (strcmp(finds[i].rule, "V-308") == 0) invalid_found = 1;
    CHECK(!sum.model_valid && invalid_found,
          "validate without peer condition: V-308 invalid, never passed");

    /* ---- バインディング ---- */
    nf = bs_check_ssr_bindings(finds, 64, &sum);
    CHECK(nf >= 0 && sum.n_errors == 0 && sum.n_warnings == 2,
          "BUS-16 bindings: 0 errors, exactly 2 unconfirmed warnings");

    free(records); free(words); free(log);
    printf("test_bussim: %s (%d failures)\n",
           fails ? "FAIL" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
