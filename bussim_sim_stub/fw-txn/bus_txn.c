#include "bus_txn.h"
#include <string.h>

void bus_txn_init(bus_txn_t * t)
{
    memset(t, 0, sizeof(*t));
    t->words_per_txn = 7;
    t->kind_format = 0;
    t->resp_slot_words = BUS_TXN_MAX_PKT_WORDS;
    t->resync_idle_counts = 1000000;   /* 仮置き（§：安全側） */
}

void bus_txn_set_rules(bus_txn_t * t, const bus_txn_rule_t * rules,
                       uint32_t n)
{
    if (n > BUS_TXN_MAX_RULES) n = BUS_TXN_MAX_RULES;
    if (rules != NULL && n > 0)
        memcpy(t->rules, rules, sizeof(bus_txn_rule_t) * n);
    t->n_rules = n;
}

int bus_txn_define_packet(bus_txn_t * t, uint8_t id,
                          const uint16_t * words, uint32_t len)
{
    if (id >= BUS_TXN_MAX_PACKETS || len > BUS_TXN_MAX_PKT_WORDS)
        return -1;
    if (len > 0) memcpy(t->packets[id], words, sizeof(uint16_t) * len);
    t->packet_len[id] = len;
    return 0;
}

void bus_txn_attach_engine(bus_txn_t * t, engine_t * engine,
                           uint16_t * resp_words, uint32_t resp_slot_words)
{
    t->engine = engine;
    t->resp_words = resp_words;
    if (resp_slot_words > 0) t->resp_slot_words = resp_slot_words;
    /* アタッチは新しいエンジン／セッションへの接続である。
     * 前のエンジンの実行記録による回収はここで打ち切る:
     * 記録カーソルを戻し、未回収の組は全て消す (A-1 経路A・B)。
     * 前セッションで破棄された応答の組が、次のセッションの
     * 表を枯渇させることはない */
    t->log_cursor = 0;
    for (int i = 0; i < BUS_TXN_MAX_PENDING; i++) t->pending[i].used = 0;
}

static void txn_log(bus_txn_t * t, uint8_t kind, uint64_t at,
                    uint16_t a, uint16_t b)
{
    if (t->log_count >= BUS_TXN_LOG_MAX) { t->stats.log_dropped++; return; }
    bus_txn_log_t * e = &t->log[(t->log_head + t->log_count) % BUS_TXN_LOG_MAX];
    e->kind = kind; e->at = at; e->a = a; e->b = b;
    t->log_count++;
}

/* パケット解釈（packet-definition の仮パッキング。
 * 案A：D0[15:12] = 種別、D0[11:0] = 通し番号、副指令 = D1。
 * 案B：D0[15:8] = 種別、通し番号 = D0[7:0]<<4 | D1[15:12]、
 *      副指令 = D1[11:0] */
static void decode(const bus_txn_t * t, const uint16_t * w,
                   uint8_t * kind, uint16_t * serial, uint16_t * cmd)
{
    if (t->kind_format == 0) {
        *kind = (uint8_t)(w[0] >> 12);
        *serial = (uint16_t)(w[0] & 0x0FFFu);
        *cmd = w[1];
    } else {
        *kind = (uint8_t)(w[0] >> 8);
        *serial = (uint16_t)(((w[0] & 0x00FFu) << 4) | (w[1] >> 12));
        *cmd = (uint16_t)(w[1] & 0x0FFFu);
    }
}

static void handle_txn(bus_txn_t * t, uint64_t now)
{
    uint8_t kind; uint16_t serial, cmd;
    decode(t, t->asm_words, &kind, &serial, &cmd);
    t->stats.rx_total++;
    txn_log(t, TXN_LOG_RX, now, kind, serial);
    if (t->in_resync) {
        /* 再同期中は境界が信頼できない。受信として記録する
         * だけで、応答は絶対に選ばない（誤応答の防止） */
        t->stats.resync_discarded++;
        txn_log(t, TXN_LOG_RESYNC_DISCARD, now, kind, serial);
        return;
    }

    const bus_txn_rule_t * hit = NULL;
    for (uint32_t i = 0; i < t->n_rules; i++) {
        const bus_txn_rule_t * r = &t->rules[i];
        if (!r->enabled) continue;
        if (r->kind != kind) continue;
        if ( ((uint16_t)(cmd & r->cmd_mask)) !=
             ((uint16_t)(r->cmd_value & r->cmd_mask)) ) continue;
        hit = r;
        break;
    }
    if (hit == NULL) {
        t->stats.no_match++;
        txn_log(t, TXN_LOG_NOMATCH, now, kind, serial);
        return;
    }
    t->stats.matched++;
    txn_log(t, TXN_LOG_MATCH, now, kind, (uint16_t) hit->response_id);
    if (hit->response_id == 0 || hit->response_id >= BUS_TXN_MAX_PACKETS ||
        t->packet_len[hit->response_id] == 0 || t->engine == NULL ||
        t->resp_words == NULL) {
        return;   /* 記録だけの一致（応答なし） */
    }

    /* 応答スロットの選択：提示中でロックされた範囲を避ける */
    uint32_t plen = t->packet_len[hit->response_id];
    for (uint32_t tries = 0; tries < BUS_TXN_RESP_SLOTS; tries++) {
        uint32_t slot = (t->resp_next_slot + tries) % BUS_TXN_RESP_SLOTS;
        uint32_t off = slot * t->resp_slot_words;
        if (!engine_region_write(t->engine, BUS_TXN_RESP_REGION, off, plen))
            continue;   /* ロック中。次のスロットへ */
        /* 要求・応答の組を先に登録する。組の空きが無ければ
         * 応答自体を諦める（対応関係の無い応答を作らない） */
        int pslot = -1;
        for (int i = 0; i < BUS_TXN_MAX_PENDING; i++)
            if (!t->pending[i].used) { pslot = i; break; }
        if (pslot < 0) {
            t->stats.resp_dropped++;
            txn_log(t, TXN_LOG_DROPPED, now, hit->response_id, 0xFF);
            return;
        }
        memcpy(t->resp_words + off, t->packets[hit->response_id],
               sizeof(uint16_t) * plen);
        /* 応答領域は常駐ストアとして loaded = capacity で
         * 登録する前提（統合側の規律）。逐次転送の高水位は
         * 使わない */
        uint32_t ev_id = 0x5EED0000u | (++t->resp_ev_seq & 0xFFFFu);
        int rc = engine_queue_present(t->engine, BUS_TXN_RESP_REGION,
                                      off, plen,
                                      now + hit->delay_counts, ev_id);
        if (rc == 0) {
            t->pending[pslot].used = 1;
            t->pending[pslot].kind = kind;
            t->pending[pslot].req_serial = serial;
            t->pending[pslot].response_id = hit->response_id;
            t->pending[pslot].resp_ev_id = ev_id;
            t->resp_next_slot = (slot + 1) % BUS_TXN_RESP_SLOTS;
            t->stats.responded++;
            txn_log(t, TXN_LOG_RESP, now, hit->response_id,
                    (uint16_t) plen);
        } else {
            t->stats.resp_dropped++;
            txn_log(t, TXN_LOG_DROPPED, now, hit->response_id,
                    (uint16_t) rc);
        }
        return;
    }
    t->stats.resp_dropped++;
    txn_log(t, TXN_LOG_DROPPED, now, hit->response_id, 0);
}

/* ---- 受信FIFO（単一生産者・単一消費者） ----
 * 生産者は fifo_tail だけを、消費者は fifo_head だけを
 * 更新する。生産者は要素を書いてから release 柵を挟んで
 * tail を公開し、消費者は tail を観測して acquire 柵を
 * 挟んでから要素を読む。要素を読む側が head を進める
 * のは読み終えた後。整列した 32 ビットの読み書きは
 * Cortex-M85 で単一コピーの原子的アクセスになる。
 * 統計の fifo_dropped／loss_events は生産者だけが書き、
 * 読む側は単調カウンタとして扱う（競合しない） */

static int fifo_push_raw(bus_txn_t * t, uint8_t kind,
                         uint16_t addr, uint16_t data)
{
    uint32_t tail = t->fifo_tail;
    uint32_t next = (tail + 1) % BUS_TXN_FIFO_DEPTH;
    if (next == t->fifo_head) return 0;   /* 満杯（1要素を空ける） */
    t->fifo_kind[tail] = kind;
    t->fifo_addr[tail] = addr;
    t->fifo_data[tail] = data;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    t->fifo_tail = next;
    return 1;
}

int bus_txn_push_word(bus_txn_t * t, uint16_t addr, uint16_t data)
{
    if (t->loss_unmarked) {
        /* 欠落印を先に入れる。入らなければ印は保留のまま
         * （FIFO が満杯なら下のデータも入らない） */
        if (fifo_push_raw(t, 1, 0, 0)) t->loss_unmarked = 0;
    }
    if (!fifo_push_raw(t, 0, addr, data)) {
        t->stats.fifo_dropped++;
        if (!t->loss_unmarked) {
            t->stats.loss_events++;
            t->loss_unmarked = 1;
        }
        return 0;
    }
    return 1;
}

static void on_loss_marker(bus_txn_t * t, uint64_t now)
{
    if (t->asm_count > 0) {
        /* 組立途中のパケットは欠落の影響を受ける。
         * 無効化し、誤った解釈・誤応答を防ぐ */
        t->stats.packets_discarded++;
        t->asm_count = 0;
    }
    txn_log(t, TXN_LOG_LOSS, now, 0, 0);
    t->in_resync = 1;
    t->last_word_at = now;
}

static void assemble_word(bus_txn_t * t, uint16_t data, uint64_t now)
{
    if (t->words_per_txn == 0 || t->words_per_txn > BUS_TXN_MAX_PKT_WORDS) {
        t->stats.assembly_dropped++;
        return;
    }
    if (t->asm_count >= t->words_per_txn) {   /* 起こり得ない保険 */
        t->stats.assembly_dropped++;
        t->asm_count = 0;
    }
    t->asm_words[t->asm_count++] = data;
    if (t->asm_count >= t->words_per_txn) {
        t->asm_count = 0;
        handle_txn(t, now);
    }
}

uint32_t bus_txn_poll(bus_txn_t * t, uint64_t now)
{
    uint32_t n = 0;
    for (;;) {
        uint32_t head = t->fifo_head;
        if (head == t->fifo_tail) break;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint8_t kind = t->fifo_kind[head];
        uint16_t data = t->fifo_data[head];
        t->fifo_head = (head + 1) % BUS_TXN_FIFO_DEPTH;
        if (kind == 1) {
            on_loss_marker(t, now);
        } else {
            t->last_word_at = now;
            assemble_word(t, data, now);
        }
        n++;
    }
    /* 要求・応答の組の後始末：応答の実行記録がエンジン側に
     * 現れた組は、対応を果たしたものとして消す */
    if (t->engine != NULL) {
        uint32_t lc = engine_log_count(t->engine);
        /* 防御 (A-1 経路B): 同一エンジンの再開始で記録件数が
         * カーソルより小さくなっていたら、カーソルを戻す */
        if (lc < t->log_cursor) t->log_cursor = 0;
        while (t->log_cursor < lc) {
            const exec_log_t * L = engine_log(t->engine, t->log_cursor++);
            if (L == NULL || L->seq_id != 0xFFu) continue;
            for (int i = 0; i < BUS_TXN_MAX_PENDING; i++) {
                if (t->pending[i].used &&
                    t->pending[i].resp_ev_id == L->ev_id) {
                    t->pending[i].used = 0;
                    break;
                }
            }
        }
    }
    /* 再同期の終了：FIFO が空で、無受信が続いたら境界を
     * 信頼し直す（メッセージは無受信区間を跨がない前提。
     * 正式な境界仕様の確定後に置き換える安全側の規則） */
    if (t->in_resync && t->resync_idle_counts > 0 &&
        (now - t->last_word_at) >= t->resync_idle_counts) {
        t->in_resync = 0;
        t->asm_count = 0;
        txn_log(t, TXN_LOG_RESYNC_END, now, 0, 0);
    }
    return n;
}

void bus_txn_write_word(bus_txn_t * t, uint16_t addr, uint16_t data,
                        uint64_t now)
{
    (void) bus_txn_push_word(t, addr, data);
    (void) bus_txn_poll(t, now);
}

int bus_txn_in_resync(const bus_txn_t * t) { return t->in_resync; }

uint32_t bus_txn_pending_count(const bus_txn_t * t)
{
    uint32_t n = 0;
    for (int i = 0; i < BUS_TXN_MAX_PENDING; i++)
        if (t->pending[i].used) n++;
    return n;
}

int bus_txn_pending_at(const bus_txn_t * t, uint32_t idx,
                       bus_txn_pending_t * out)
{
    for (int i = 0; i < BUS_TXN_MAX_PENDING; i++) {
        if (!t->pending[i].used) continue;
        if (idx-- > 0) continue;
        out->kind = t->pending[i].kind;
        out->req_serial = t->pending[i].req_serial;
        out->response_id = t->pending[i].response_id;
        out->resp_ev_id = t->pending[i].resp_ev_id;
        return 0;
    }
    return -1;
}

uint32_t bus_txn_log_count(const bus_txn_t * t) { return t->log_count; }

const bus_txn_log_t * bus_txn_log(const bus_txn_t * t, uint32_t idx)
{
    if (idx >= t->log_count) return NULL;
    return &t->log[(t->log_head + idx) % BUS_TXN_LOG_MAX];
}

void bus_txn_stats(const bus_txn_t * t, bus_txn_stats_t * out)
{
    *out = t->stats;
}
