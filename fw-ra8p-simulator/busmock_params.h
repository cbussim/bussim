/*
 * busmock_params.h - バスシミュレータ共有パラメータ定義
 *
 * RA8Dシミュレータ / RA8P対抗側 / PCアプリ の3者が共有する定義。
 * ツールチェーン非依存の素のCで書くこと（FSP 5.1/GCC と FSP 6.2/LLVM
 * の両方でそのまま通すため）。仕様の正本は parameters.md（P-01〜P-34）、
 * メッセージ形式は packet-definition.md（仮定義 v0.1）、PC間通信は
 * protocol.md v0.3。
 *
 * 方針：バス通信に関わる値はここに集約し、コードに直書きしない。
 * 既定値はこのヘッダに持ち、実行時はPCアプリから一括（864バイト）／
 * 個別に上書きできる（P-25／P-26）。
 */
#ifndef BUSMOCK_PARAMS_H
#define BUSMOCK_PARAMS_H

#include <stdint.h>
#include <stdbool.h>

/* ---- 基本定数（確定） ---- */
#define BUSMOCK_BUS_WIDTH_BITS     16u   /* P-01 */
#define BUSMOCK_MSG_WORDS          7u    /* P-02: 1メッセージ=7ワード=14バイト */
#define BUSMOCK_MSG_BYTES          (BUSMOCK_MSG_WORDS * 2u)
#define BUSMOCK_SWEEP_INTERVAL     8u    /* P-03: リプライ8回にスイープ1回 */
#define BUSMOCK_SWEEP_WORDS        7u    /* P-04 */
#define BUSMOCK_SECTORS_PER_REV    64u   /* P-10: セクタ通知は1周64回 */
#define BUSMOCK_PARAM_ALL_SIZE     864u  /* P-25: パラメータ一括サイズ[バイト] */
#define BUSMOCK_HC_PERIOD_MS_DEF   500u  /* P-08: ヘルスチェック周期（既定、設定可能） */
#define BUSMOCK_HC_DEADLINE_US     100u  /* P-09: ヘルスチェック応答期限（必達） */
#define BUSMOCK_DISPLAY_PERIOD_MS  100u  /* P-22: 表示データ周期 */
#define BUSMOCK_ALARM_CYCLE_MS     1000u /* P-23: アラーム送出周期（蓄積は100 ms） */

/* ---- 種別コード（P-31、確定分のみ） ---- */
#define BUSMOCK_KIND_SWEEP   0x8u  /* データ部1バイト目: スイープ */
#define BUSMOCK_KIND_REPLY   0xCu  /* データ部1バイト目: リプライ */
#define BUSMOCK_KIND_MODES_CTRL 0xAu /* データ部1バイト目: Mode S制御信号
                                        （オールコール、ロールコール等。P-35） */
/* 表示・アラームのコードは未提示（要確認）。確定するまで 0 を仮置きとし、
 * その種別は送出しない。 */
#define BUSMOCK_KIND_UNSET   0x0u

/* 通し番号は種別ごとに独立した12ビットカウンタ（P-32） */
#define BUSMOCK_SEQ_BITS     12u
#define BUSMOCK_SEQ_MASK     0x0FFFu

/* ---- 送信モード（P-33、protocol.md v0.3 の START と一致） ---- */
typedef enum
{
    BUSMOCK_MODE_FLOOD     = 0, /* 最高速フラッド（上限実測） */
    BUSMOCK_MODE_EQUIV_900 = 1, /* 900件相当 */
    BUSMOCK_MODE_EQUIV_250 = 2, /* 250機相当 */
    BUSMOCK_MODE_MODEL_A   = 3, /* EMS Model A相当（15 RPM） */
    BUSMOCK_MODE_MODEL_B   = 4, /* EMS Model B相当（10 RPM） */
} busmock_send_mode_t;

/* ---- 種別＋通し番号のパッキング形式（packet-definition.md） ---- */
typedef enum
{
    BUSMOCK_KIND_FORMAT_NIBBLE = 0, /* 案A（正）: D0[15:12]=種別, D0[11:0]=通し番号 */
    BUSMOCK_KIND_FORMAT_BYTE   = 1, /* 案B: D0[15:8]=種別, D0[7:0]=番号上位, D1[15:12]=番号下位 */
} busmock_kind_format_t;

/* ---- 個別パラメータ設定のID（protocol.md v0.3 SET_PARAM_ONE） ---- */
typedef enum
{
    BUSMOCK_PARAM_HC_PERIOD_MS       = 1,  /* P-08 */
    BUSMOCK_PARAM_IRQ0_POLARITY      = 2,  /* P-07 */
    BUSMOCK_PARAM_IRQ2_POLARITY      = 3,  /* P-07 */
    BUSMOCK_PARAM_SECTOR_PERIOD_CNT  = 4,  /* P-11/P-16: 内部クロックのカウント数 */
    BUSMOCK_PARAM_IRQ_PULSE_CNT      = 5,  /* P-17: IRQ波形（カウント数） */
    BUSMOCK_PARAM_RESP_DELAY_CNT     = 6,  /* P-18: FPGA応答待ち模擬（カウント数） */
    BUSMOCK_PARAM_HDR_WORDS          = 7,  /* P-28: ヘッダ部ワード数（仮置き0） */
    BUSMOCK_PARAM_KIND_FORMAT        = 8,  /* packet-definition 案A/案B */
    BUSMOCK_PARAM_SWEEP_INTERVAL     = 9,  /* P-03 */
    BUSMOCK_PARAM_DISPLAY_PERIOD_MS  = 10, /* P-22 */
    BUSMOCK_PARAM_ALARM_CYCLE_MS     = 11, /* P-23 */
    BUSMOCK_PARAM_READ_ADDR          = 12, /* P-14: 読取アドレス（要確認） */
    BUSMOCK_PARAM_KIND_DISPLAY       = 13, /* 表示の種別コード（要確認） */
    BUSMOCK_PARAM_KIND_ALARM         = 14, /* アラームの種別コード（要確認） */
} busmock_param_id_t;

/* ---- パラメータ一式（864バイト一括の論理構造。実レイアウトは要確認） ---- */
typedef struct
{
    uint32_t hc_period_ms;        /* P-08 */
    uint32_t irq0_polarity;       /* P-07: 0=負論理, 1=正論理（仮置き） */
    uint32_t irq2_polarity;       /* P-07 */
    uint32_t sector_period_cnt;   /* P-11/P-16: セクタ周期（カウント数、0=未設定） */
    uint32_t irq_pulse_cnt;       /* P-17: IRQパルス幅（カウント数） */
    uint32_t resp_delay_cnt;      /* P-18: 応答遅延模擬（カウント数） */
    uint32_t hdr_words;           /* P-28: ヘッダ部ワード数（仮置き0） */
    uint32_t kind_format;         /* busmock_kind_format_t */
    uint32_t sweep_interval;      /* P-03 */
    uint32_t display_period_ms;   /* P-22 */
    uint32_t alarm_cycle_ms;      /* P-23 */
    uint32_t read_addr;           /* P-14（要確認） */
    uint32_t kind_display;        /* 未提示（要確認） */
    uint32_t kind_alarm;          /* 未提示（要確認） */
} busmock_params_t;

static inline void busmock_params_init_defaults(busmock_params_t * p)
{
    p->hc_period_ms      = BUSMOCK_HC_PERIOD_MS_DEF;
    p->irq0_polarity     = 0u;
    p->irq2_polarity     = 0u;
    p->sector_period_cnt = 0u; /* ボード側で内部クロックから換算して設定する */
    p->irq_pulse_cnt     = 0u;
    p->resp_delay_cnt    = 0u;
    p->hdr_words         = 0u;
    p->kind_format       = (uint32_t) BUSMOCK_KIND_FORMAT_NIBBLE;
    p->sweep_interval    = BUSMOCK_SWEEP_INTERVAL;
    p->display_period_ms = BUSMOCK_DISPLAY_PERIOD_MS;
    p->alarm_cycle_ms    = BUSMOCK_ALARM_CYCLE_MS;
    p->read_addr         = 0u; /* 要確認 */
    p->kind_display      = BUSMOCK_KIND_UNSET;
    p->kind_alarm        = BUSMOCK_KIND_UNSET;
}

/* ---- D0ワードの組み立て／分解（packet-definition.md 仮パッキング） ---- */
static inline uint16_t busmock_pack_d0(busmock_kind_format_t fmt, uint8_t kind, uint16_t seq)
{
    seq = (uint16_t) (seq & BUSMOCK_SEQ_MASK);
    if (fmt == BUSMOCK_KIND_FORMAT_BYTE)
    {
        return (uint16_t) (((uint16_t) kind << 8) | (uint16_t) (seq >> 4));
    }
    return (uint16_t) (((uint16_t) (kind & 0x0Fu) << 12) | seq);
}

static inline uint8_t busmock_unpack_kind(busmock_kind_format_t fmt, uint16_t d0)
{
    if (fmt == BUSMOCK_KIND_FORMAT_BYTE)
    {
        return (uint8_t) (d0 >> 8);
    }
    return (uint8_t) ((d0 >> 12) & 0x0Fu);
}

static inline uint16_t busmock_unpack_seq(busmock_kind_format_t fmt, uint16_t d0, uint16_t d1)
{
    if (fmt == BUSMOCK_KIND_FORMAT_BYTE)
    {
        return (uint16_t) (((uint16_t) (d0 & 0x00FFu) << 4) | (uint16_t) ((d1 >> 12) & 0x0Fu));
    }
    return (uint16_t) (d0 & BUSMOCK_SEQ_MASK);
}

#endif /* BUSMOCK_PARAMS_H */
