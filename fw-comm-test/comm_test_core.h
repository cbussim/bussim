/*
 * comm_test_core.h -- 通信テストプログラム（基板側）ハード非依存部
 *
 * 仕様フルセットのシミュレーター（fw-ra8d-sender / fw-ra8p-receiver）に
 * 先立って、バス⇔LAN の往復が通ることだけを確認する疎通テスト用。
 * parameters.md の全仕様（モード選択・ヘルスチェック・パラメータ設定
 * フレーム等）は意図的に入れていない。protocol.md v0.3 の PC⇔RA8D
 * フレーム（0xAA55…）とも別物で、ここで使うのは本テスト専用の
 * 最小フレームである。
 * ただしパケット定義の設定可能性（pkt_def_t の UDP 受信・切替・生成
 * への反映）だけは、このプログラムがシミュレータの骨格になるため
 * 先行して入れている（本ヘッダ後半）。
 *
 * 処理の流れ（ユーザー指定）：
 *   IRQ0割込み → バスから7ワード取込 → UDP送信用に加工 →
 *   メッセージキュー → タスクが読出 → サーバ（PC）へUDP送信
 *   逆向き：サーバからUDP受信 → キュー → IRQ0のタイミングで
 *   バスへ7ワード書出。これを繰り返す。
 *
 * 本ヘッダは素のCのみ（FSP／FreeRTOS非依存）。ホストgccで確認可能。
 */
#ifndef COMM_TEST_CORE_H
#define COMM_TEST_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "busmock_params.h"   /* BUSMOCK_MSG_WORDS=7（P-02） */

/* ------------------------------------------------------------------ */
/* UDPテストフレーム（本テスト専用の最小形式。双方向で同じ形）        */
/*                                                                     */
/*   offset 0: マジック u16 = 0x4354（"CT"、little-endian格納）        */
/*   offset 2: 通しカウンタ u32（送信側が1ずつ増やす）                 */
/*   offset 6: バスメッセージ 7ワード（u16×7、little-endian）          */
/*   合計 20 バイト                                                    */
/* ------------------------------------------------------------------ */

#define COMM_TEST_UDP_MAGIC      (0x4354u) /* "CT" */
#define COMM_TEST_UDP_FRAME_LEN  (2u + 4u + BUSMOCK_MSG_BYTES) /* = 20 */

/* キューの深さ（両方向共通の目安。詰まりは統計の溢れ数で検出する） */
#define COMM_TEST_QUEUE_DEPTH    (16u)

/* ------------------------------------------------------------------ */
/* キューの中身の型                                                    */
/* ------------------------------------------------------------------ */

/* バスメッセージ1件（7ワード） */
typedef struct
{
    uint16_t words[BUSMOCK_MSG_WORDS];
} comm_bus_msg_t;

/* UDPテストフレーム1件（加工済みのバイト列そのままをキューに載せる） */
typedef struct
{
    uint8_t bytes[COMM_TEST_UDP_FRAME_LEN];
} comm_udp_frame_t;

/* ------------------------------------------------------------------ */
/* 統計                                                                */
/* ------------------------------------------------------------------ */

typedef struct
{
    uint32_t irq_count;          /* IRQ0割込み回数 */
    uint32_t bus_rx_msgs;        /* バス→取込できた件数 */
    uint32_t udp_tx_msgs;        /* サーバへUDP送信できた件数 */
    uint32_t udp_rx_msgs;        /* サーバから正常に受けた件数 */
    uint32_t bus_tx_msgs;        /* バスへ書出できた件数 */
    uint32_t rx_queue_overflows; /* 取込側キュー満杯で捨てた件数 */
    uint32_t tx_queue_drops;     /* 書出側キュー満杯で捨てた件数 */
    uint32_t udp_tx_errors;      /* UDP送信失敗件数 */
    uint32_t udp_rx_errors;      /* マジック不一致／長さ異常の受信件数 */
    uint32_t pkt_def_accepted;   /* パケット定義：受理した件数 */
    uint32_t pkt_def_rejected;   /* パケット定義：検証で弾いた件数 */
    uint32_t pkt_def_switches;   /* パケット定義：activeへ切り替わった回数 */
    uint32_t pkt_gen_msgs;       /* 定義生成でバスへ書出した件数 */
} comm_stats_t;

void comm_stats_reset(comm_stats_t * p_stats);

/* ------------------------------------------------------------------ */
/* フレーム整形（little-endianを明示的に読み書きする）                 */
/* ------------------------------------------------------------------ */

/* 7ワード＋通しカウンタからUDPテストフレームを組み立てる */
void comm_udp_build(uint32_t seq, const uint16_t words[BUSMOCK_MSG_WORDS],
                    comm_udp_frame_t * p_out);

/* 受信バイト列を検証して7ワードを取り出す。
 * マジック不一致／長さ不足なら false（words は触らない）。
 * p_seq_out は NULL 可。 */
bool comm_udp_parse(const uint8_t * p_buf, size_t len,
                    uint32_t * p_seq_out,
                    uint16_t words_out[BUSMOCK_MSG_WORDS]);

/* ------------------------------------------------------------------ */
/* パケット定義（PCからUDPで受ける設定）                               */
/*                                                                     */
/* このプログラムはシミュレータの骨格になるため、パケット定義は        */
/* 固定せず、外部のPCからUDPで渡せるようにする。渡し方は               */
/* 「定期的に」でも「繰り返し再生なら最初だけ」でもよく、基板側は       */
/* 最後に受理した定義を保持する。途中で新しい定義が来たら、次の         */
/* メッセージ境界（次のメッセージ生成開始時）から送出が新しい定義に     */
/* 切り替わる。メッセージの途中では絶対に切り替えない。                 */
/* 定義が一度も来ていない間は既定値で動く。                            */
/* ------------------------------------------------------------------ */

/* 定義データグラム：固定長24バイト（u16×12、little-endian）。
 *   [0] magic = 0xDF10
 *   [1] version = 1
 *   [2] msg_words        [3] kind_format     [4] kind_reply
 *   [5] kind_sweep       [6] sweep_interval  [7] hdr_words
 *   [8] payload_pattern  [9..11] reserved（0。将来用）
 * 受信用UDPポートはデータ用（50021）と分けて 50022。 */
#define COMM_PKT_DEF_MAGIC     (0xDF10u)
#define COMM_PKT_DEF_VERSION   (1u)
#define COMM_PKT_DEF_DGRAM_LEN (24u)
#define COMM_PKT_DEF_UDP_PORT  (50022u)

/* payload_pattern の値 */
#define COMM_PKT_PAYLOAD_INCREMENT (0u) /* 増分：ワードごとに+1する値 */
#define COMM_PKT_PAYLOAD_FIXED     (1u) /* 固定：COMM_PKT_FIXED_WORD */
#define COMM_PKT_PAYLOAD_COUNTER   (2u) /* カウンタ：そのメッセージの送信カウンタ値 */

/* 固定パターンの値（payload_pattern = 1 のとき） */
#define COMM_PKT_FIXED_WORD        (0xA55Au)

typedef struct
{
    uint16_t msg_words;       /* 1メッセージのワード数（既定 7 = BUSMOCK_MSG_WORDS） */
    uint16_t kind_format;     /* busmock_kind_format_t（0=案Aニブル／1=案Bバイト） */
    uint16_t kind_reply;      /* リプライの種別コード（既定 0xC、P-31） */
    uint16_t kind_sweep;      /* スイープの種別コード（既定 0x8、P-31） */
    uint16_t sweep_interval;  /* リプライ何通ごとにスイープ1通（既定 8、P-03。0=スイープなし） */
    uint16_t hdr_words;       /* ヘッダ部のワード数（既定 0、P-28。データ部はこの後ろ） */
    uint16_t payload_pattern; /* COMM_PKT_PAYLOAD_*（既定 0=増分） */
} pkt_def_t;

/* 既定値を入れる（busmock_params.h の busmock_params_init_defaults と一致） */
void comm_pkt_def_defaults(pkt_def_t * p_def);

/* 定義の値域検証。通過しなければ false */
bool comm_pkt_def_validate(const pkt_def_t * p_def);

/* 定義データグラムを解釈する。magic／version／値域の検証を通った
 * 場合のみ true で p_out に定義が入る。 */
bool comm_pkt_def_parse(const uint8_t * p_buf, size_t len, pkt_def_t * p_out);

/* ------------------------------------------------------------------ */
/* 定義の保持（pending/active）とテストメッセージ生成                  */
/*                                                                     */
/* offer で受理した定義は pending に置かれ、build_next の先頭          */
/* （＝次のメッセージ生成開始時＝メッセージ境界）でだけ active に       */
/* 切り替わる。生成は active な定義だけを見て行うため、1メッセージの   */
/* 途中で定義が混ざることはない。                                      */
/* 切替時は種別ごとの通し番号とスイープ間隔の数えを 0 に戻す           */
/* （新しい定義＝新しいストリームとして始める）。全種別共通の          */
/* 送信カウンタと増分カウンタは切替を跨いで継続する。                  */
/* ------------------------------------------------------------------ */

typedef struct
{
    pkt_def_t active;         /* 適用中の定義 */
    pkt_def_t pending;        /* 受理済み・未適用の定義 */
    bool      pending_valid;  /* pending が有効か */
    uint16_t  seq_reply;      /* リプライ通し番号（12ビットで回す） */
    uint16_t  seq_sweep;      /* スイープ通し番号（12ビットで回す） */
    uint32_t  replies_in_row; /* 前回スイープからのリプライ数 */
    uint32_t  send_counter;   /* 全種別共通の送信カウンタ（D1/D2用） */
    uint32_t  incr_counter;   /* 増分パターン用カウンタ */
    uint32_t  def_accepted;   /* 受理した定義の数 */
    uint32_t  def_rejected;   /* 検証で弾いた定義の数 */
    uint32_t  def_switches;   /* active へ切り替わった回数 */
} comm_pkt_gen_t;

/* 既定値で初期化する（active=既定値、pending 無効、カウンタ 0） */
void comm_pkt_gen_init(comm_pkt_gen_t * p_gen);

/* 定義を受理して pending に置く（既に pending があれば最新のものに
 * 置き換える）。検証を通らなければ false で def_rejected を数える。
 * 注意：pending の書き換えと build_next 側の読みが競合しないよう、
 * 呼び出し側で割込みとの排他を取ること（グルー側の責務）。 */
bool comm_pkt_def_offer(comm_pkt_gen_t * p_gen, const pkt_def_t * p_def);

/* テストメッセージを1件生成する。先頭で pending→active の切替を行い、
 * active な定義で組み立てる。配置は packet-definition.md の仮定義に
 * 従う：先頭 hdr_words ワードはヘッダ部（中身未定のため 0）、
 * データ部 D0 = 種別＋通し番号（busmock_pack_d0）、D1 = 送信カウンタ
 * 下位、D2 = 送信カウンタ上位、残りは payload_pattern。
 * 案B（バイト形式）では通し番号の下位4ビットが D1 の上位ニブルを
 * 共用する（packet-definition.md の案B。カウンタ下位は 12 ビットに
 * マスクされる）。
 * 戻り値は論理メッセージ長（＝active.msg_words）。words_out の
 * それ以降は 0 で埋める（物理転送は従来どおり7ワード固定）。 */
uint32_t comm_pkt_build_next(comm_pkt_gen_t * p_gen,
                             uint16_t words_out[BUSMOCK_MSG_WORDS]);

#endif /* COMM_TEST_CORE_H */
