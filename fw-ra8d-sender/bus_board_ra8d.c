/*
* bus_board_ra8d.c - AP-RA8D-0A ボード層（FSP依存、送信側＝FPGA役）
*
* busmock_core（ハード非依存）に対する実機側の実装：
* - SDRAM蓄積バッファ（memoryサンプルの型：".sdrams"＋bsp_sdram_init()）
* - バス提示（GPIO直接操作。雛形 bus_slave_ra8d.c のレジスタ操作を継承）
* - セクタ通知波形（GPT g_timer0、timer_pwmサンプルの型。ハードウェア生成）
* - ヘルスチェック応答（外部割込み。最優先経路、タスクでは作らない）
* - PC間トランスポート（FreeRTOS+TCP の UDP。etherサンプルの型）
* - net スレッド／供給スレッドのエントリ
*
*
* 1. スレッド：net スレッド（etherサンプル既存）に加え、供給スレッド
* serve_thread を追加（エントリ名 serve_thread_entry）。
* 優先度は 供給 > net（FreeRTOSは数が大きいほど高い）。
* 2. GPT：g_timer0 を周期／PWMモード、出力 GTIOCB をセクタ通知ピンへ。
* コールバック名を busmock_sector_gpt_callback に設定。
* 分周 TPCS は /1 とする（カウント＝PCLKDサイクルとして扱う）。
* TODO(P-21)
* ※ etherサンプルの g_timer0 は周期モード1µs・コールバック無しが
* 既定（2026-11-11 実生成物で確認）。上記のPWM化とピン割当ては
* コンフィギュレータでの変更が必須。
* 3. 外部割込み：インスタンス名 g_external_irq_hc で1チャネル追加し、
* コールバック名を busmock_hc_irq_callback に設定。割込み優先度は
* 最も高くする（100µs応答 P-09 のため）。要求ピンは下記仮置きピン。
* 4. ピン設定：D0–D15＝GPIO出力、A0–A13／RD＝GPIO入力、下記の
* CN2系仮置きピンを GPIO 入出力に設定（バス機能にしない）。
* 5. リンカ：SDRAMセクション ".sdrams" の配置（memoryサンプルの
* 設定を取り込む。etherサンプル単体には無い場合がある）。
* 6. hal_entry 側で g_ether0_mac_address（EEPROM読み、etherサンプル
* 由来）を用意し、起動時に bus_mock_sender_init() を呼ぶ。
*
*
* TODO(P-07) IRQ極性：仮置き＝負論理（パラメータ既定0）。GPT出力の
* 極性反転はピン側設定で吸収する想定。
* TODO(P-13) FLAG位置：仮置きとして IRQ2 線そのものをフラグ兼用とし、
* メッセージ読了でこちらが落とす。本番はFPGA記録で確定。
* TODO(P-14) 読取アドレス：パラメータ read_addr の下位14ビットで照合。
* 既定0（雛形の BUS_FIFO_ADDR と同じ）。
* TODO(P-16/P-21) セクタ周期カウントの換算：GPT源クロックを
* 120 MHz と仮置き（ra_cfg: PCLKD Div/4。絶対値はクロック
* ツリー起点の確認待ち）。パラメータ sector_period_cnt が
* 設定されればそちらが正。
* TODO(P-17/P-19) IRQパルス幅：仮置き＝セクタ周期の1/10。
* TODO(P-18) RESP_DELAY の単位：CPUサイクル（DWT）と解釈して仮置き。
* TODO(P-20) ヘルスチェック波形と期限超過の実測：応答パルス幅は
* 仮置き10 µs。期限超過の判定には要求エッジのハードウェア
* 時刻（GPT入力キャプチャ）が要り、現状は「超過なし」固定。
* TODO(ポート) UDPポート番号 5000 は仮置き。PCアプリ側と合わせる。
* TODO(IP) 静的IPは etherサンプルと同じ 192.168.1.200。RA8P ch0
* サンプルも.200 なので、同時接続時は片側を変更する。
*/

#include "busmock_board.h"
#include "busmock_core.h"
#include "busmock_params.h"

#include "hal_data.h" /* FSP生成：g_timer0等のインスタンス宣言 */
#include "iodefine.h" /* R_PORTx レジスタ定義 */
#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* CN2系信号の仮置きピン（ベンチ配線用。本番割付とは無関係） */
/* PORT8 bit0: （セクタ通知はGPT GTIOCB出力。ピン自体はFSP設定） */
/* PORT8 bit1: IRQ2出力（リプライ割込／FLAG兼用、TODO(P-13)） */
/* PORT8 bit2: ヘルスチェック応答出力 */
/* PORT8 bit3: ヘルスチェック要求入力（外部割込みに接続） */
/* ------------------------------------------------------------------ */
#define PIN_IRQ2_OUT_MASK (1u << 1)
#define PIN_HC_RESP_MASK (1u << 2)

/* GPT源クロック仮置き TODO(P-16): PCLKD Div/4 → 120 MHz 想定 */
#define GPT_SOURCE_HZ (120000000u)
/* ヘルスチェック応答パルス幅の仮置き TODO(P-20): 4800サイクル≒10 µs */
#define HC_RESP_PULSE_CYCLES (4800u)
/* ヘルスチェック応答期限 P-09: 100 µs = 480 MHz で 48000サイクル */
#define HC_DEADLINE_CYCLES (48000u)

#define UDP_PORT (5000u) /* TODO(ポート): 仮置き */
#define NET_POLL_MS (10u) /* netスレッドの受信タイムアウト */

/* CustomBSP（memoryサンプル）のSDRAM初期化。宣言はBSPヘッダ側にある
* 想定だが、ここでは extern で受ける。TODO: 実プロジェクトで確認。 */
extern void bsp_sdram_init(void);

/* etherサンプルの hal_entry が EEPROM から読んで用意する MAC */
extern uint8_t g_ether0_mac_address[6];

/* ------------------------------------------------------------------ */
/* SDRAM蓄積バッファ（memoryサンプルの型） */
/* 64 MB のうち 56 MB を使用：2,800万語＝400万メッセージ分 */
/* ------------------------------------------------------------------ */
#define SDRAM_BUFFER_WORDS (28000000u)

static uint16_t g_msg_buffer[SDRAM_BUFFER_WORDS]
__attribute__((section(".sdrams")));

uint16_t * bus_board_buffer(uint32_t * p_words_out)
{
if (p_words_out!= NULL)
{
*p_words_out = SDRAM_BUFFER_WORDS;
}
return g_msg_buffer;
}

/* ------------------------------------------------------------------ */
/* バス提示（雛形のレジスタ操作を継承） */
/* D0-D6: PORT6 bit1-7 / D7: PORTA bit0 */
/* D8-D14: PORT6 bit9-15 / D15: PORTA bit8 */
/* A0: P112 / A1-A13: PORT3 bit0-12 / RD: PA01（負論理） */
/* ------------------------------------------------------------------ */

static inline void bus_drive_word(uint16_t w)
{
uint32_t p6 = ((uint32_t) (w & 0x007Fu) << 1)
| ((uint32_t) (w & 0x7F00u) << 1);
uint32_t pa = ((uint32_t) (w & 0x0080u) >> 7)
| ((uint32_t) (w & 0x8000u) >> 7);

R_PORT6->PODR = (R_PORT6->PODR & ~0x0000FEFEu) | (p6 & 0x0000FEFEu);
R_PORTA->PODR = (R_PORTA->PODR & ~0x00000101u) | (pa & 0x00000101u);
}

static inline uint16_t bus_read_addr(void)
{
uint32_t a_hi = R_PORT3->PIDR & 0x1FFFu; /* A1-A13 */
uint32_t a_lo = (R_PORT1->PIDR >> 12) & 0x1u; /* A0 = P112 */
return (uint16_t) ((a_hi << 1) | a_lo);
}

static inline bool bus_rd_active(void)
{
return ((R_PORTA->PIDR >> 1) & 0x1u) == 0u; /* RD = PA01 */
}

/* IRQ2（リプライ割込／FLAG兼用）の駆動。極性はパラメータ P-07 */
static void bus_drive_irq2(bool assert_line)
{
const busmock_params_t * p = busmock_core_params();
bool level_high = (p->irq2_polarity!= 0u)? assert_line:!assert_line;
if (level_high)
{
R_PORT8->PODR |= PIN_IRQ2_OUT_MASK;
}
else
{
R_PORT8->PODR &= ~PIN_IRQ2_OUT_MASK;
}
}

/* ------------------------------------------------------------------ */
/* DWTサイクロカウンタ（遅延・期限の計測用） */
/* ------------------------------------------------------------------ */

static inline uint32_t dwt_cycles(void)
{
return DWT->CYCCNT;
}

static void dwt_spin_cycles(uint32_t cycles)
{
uint32_t t0 = dwt_cycles();
while ((dwt_cycles() - t0) < cycles)
{
/* バス応答遅延の模擬（P-18）／応答パルス幅の生成に使う */
}
}

/* ------------------------------------------------------------------ */
/* セクタ通知（GPT g_timer0：ハードウェア波形生成） */
/* ------------------------------------------------------------------ */

static volatile uint32_t g_sector_ticks; /* GPT割込み→netスレッドへ */
static uint32_t g_applied_period_cnt; /* 反映済みの周期カウント */
static uint32_t g_applied_pulse_cnt; /* 反映済みのパルス幅カウント */

/* FSPのコールバック名として設定する（ファイル冒頭のTODO参照） */
void busmock_sector_gpt_callback(timer_callback_args_t * p_args)
{
if ((p_args!= NULL) && (p_args->event == TIMER_EVENT_CYCLE_END))
{
g_sector_ticks++;
}
}

uint32_t bus_board_sector_take_ticks(void)
{
/* 読んで0に戻すと、その間に来た割込み分を落とす。読んだ分だけ引く */
uint32_t n = g_sector_ticks;
g_sector_ticks -= n;
return n;
}

/* セクタ周期カウントの決定：パラメータ優先、0なら 62.5 ms（P-11仮置き）
* を GPT_SOURCE_HZ で換算する。TODO(P-16) */
static uint32_t sector_period_counts(void)
{
const busmock_params_t * p = busmock_core_params();
if (p->sector_period_cnt!= 0u)
{
return p->sector_period_cnt;
}
return (uint32_t) (((uint64_t) GPT_SOURCE_HZ * 625u) / 10000u);
}

void bus_board_apply_waveform_params(void)
{
const busmock_params_t * p = busmock_core_params();
uint32_t period = sector_period_counts();
uint32_t pulse = (p->irq_pulse_cnt!= 0u)? p->irq_pulse_cnt
: (period / 10u); /* TODO(P-19) */
if ((period == g_applied_period_cnt) && (pulse == g_applied_pulse_cnt))
{
return;
}
(void) R_GPT_PeriodSet(&g_timer0_ctrl, period);
(void) R_GPT_DutyCycleSet(&g_timer0_ctrl, pulse, GPT_IO_PIN_GTIOCB);
g_applied_period_cnt = period;
g_applied_pulse_cnt = pulse;
}

/* ------------------------------------------------------------------ */
/* ヘルスチェック応答（割込み経路。I-01） */
/* 要求エッジ→応答ピンを割込み内で即駆動する。期限の実測には要求 */
/* エッジのハードウェア時刻が要るため、超過判定は当面 false 固定。 */
/* TODO(P-20)：GPT入力キャプチャでエッジ時刻を採る形に置き換える。 */
/* ------------------------------------------------------------------ */

static bool hc_deadline_exceeded(void)
{
return false; /* TODO(P-20) */
}

/* FSPのコールバック名として設定する（ファイル冒頭のTODO参照） */
void busmock_hc_irq_callback(external_irq_callback_args_t * p_args)
{
(void) p_args;
/* 1) 応答ピンを最優先で駆動する（これが100 µs期限 P-09 の本体） */
R_PORT8->PODR |= PIN_HC_RESP_MASK;
/* 2) 要求を数える（カウンタ加算のみ、ISR安全） */
busmock_core_note_hc_request(hc_deadline_exceeded());
/* 3) 応答パルス幅（仮置き）だけ保持して落とす */
dwt_spin_cycles(HC_RESP_PULSE_CYCLES);
R_PORT8->PODR &= ~PIN_HC_RESP_MASK;
}

/* ------------------------------------------------------------------ */
/* トランスポート（UDP／FreeRTOS+TCP、etherサンプルの型） */
/* ------------------------------------------------------------------ */

static Socket_t g_udp_sock = FREERTOS_SOCKET_INVALID;
static struct freertos_sockaddr g_pc_addr;
static bool g_pc_known;

void bus_board_transport_write(const uint8_t * p_data, uint32_t length)
{
if ((g_udp_sock == FREERTOS_SOCKET_INVALID) ||!g_pc_known)
{
return; /* 相手未確定なら捨てる */
}
(void) FreeRTOS_sendto(g_udp_sock, p_data, length, 0,
&g_pc_addr, (socklen_t) sizeof g_pc_addr);
}

static bool udp_open(void)
{
g_udp_sock = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_DGRAM,
FREERTOS_IPPROTO_UDP);
if (g_udp_sock == FREERTOS_SOCKET_INVALID)
{
return false;
}
struct freertos_sockaddr addr;
memset(&addr, 0, sizeof addr);
addr.sin_family = FREERTOS_AF_INET;
addr.sin_port = FreeRTOS_htons(UDP_PORT);
addr.sin_address.ulIP_IPv4 = FREERTOS_INADDR_ANY;
if (FreeRTOS_bind(g_udp_sock, &addr, (socklen_t) sizeof addr)!= 0)
{
(void) FreeRTOS_closesocket(g_udp_sock);
g_udp_sock = FREERTOS_SOCKET_INVALID;
return false;
}
TickType_t timeout = pdMS_TO_TICKS(NET_POLL_MS);
(void) FreeRTOS_setsockopt(g_udp_sock, 0, FREERTOS_SO_RCVTIMEO,
&timeout, (socklen_t) sizeof timeout);
return true;
}

/* ------------------------------------------------------------------ */
/* net スレッド（T-01/T-03）：IP初期化→受信→コア受け渡し */
/* ------------------------------------------------------------------ */

void net_thread_entry(void * pvParameters)
{
(void) pvParameters;

/* 静的IP（etherサンプルと同じ値。TODO(IP)参照） */
static const uint8_t ip[4] = {192, 168, 1, 200};
static const uint8_t mask[4] = {255, 255, 255, 0};
static const uint8_t gateway[4] = {192, 168, 1, 254};
static const uint8_t dns[4] = {192, 168, 1, 254};
FreeRTOS_IPInit(ip, mask, gateway, dns, g_ether0_mac_address);

while (FreeRTOS_IsNetworkUp() == pdFALSE)
{
vTaskDelay(pdMS_TO_TICKS(10));
}
while (!udp_open())
{
vTaskDelay(pdMS_TO_TICKS(100));
}
busmock_core_send_log("sender: UDP ready");

static uint8_t rx_chunk[2048];
for (;;)
{
struct freertos_sockaddr from;
socklen_t from_len = (socklen_t) sizeof from;
int32_t n = FreeRTOS_recvfrom(g_udp_sock, rx_chunk, sizeof rx_chunk, 0,
&from, &from_len);
uint32_t now_ms = (uint32_t) (xTaskGetTickCount() * portTICK_PERIOD_MS);
if (n > 0)
{
g_pc_addr = from; /* 応答先は直近の送信元 */
g_pc_known = true;
busmock_core_rx_bytes(rx_chunk, (uint32_t) n, now_ms);
}

/* GPTが溜めたセクタティックをコアへ渡す */
uint32_t ticks = bus_board_sector_take_ticks();
while (ticks-- > 0u)
{
busmock_core_on_sector_tick();
}

bus_board_apply_waveform_params();
busmock_core_poll(now_ms);
}
}

/* ------------------------------------------------------------------ */
/* 供給スレッド（T-02）：RD監視と語の先行提示 */
/* 方針（雛形を継承）：現ポインタの語を常時駆動し、アドレス一致の */
/* RD立ち上がりでコアのポインタを進める。RD立ち下がりでは必要なら */
/* 応答遅延の模擬（P-18）を入れる。 */
/* ------------------------------------------------------------------ */

void serve_thread_entry(void * pvParameters)
{
(void) pvParameters;
bool rd_prev = false;
bool addr_latched = false;
uint16_t driven_word = 0xFFFFu;
bool irq_asserted = false;

for (;;)
{
if (!busmock_core_serving())
{
if (irq_asserted)
{
bus_drive_irq2(false);
irq_asserted = false;
}
rd_prev = false;
addr_latched = false;
vTaskDelay(pdMS_TO_TICKS(1));
continue;
}

/* 先行提示：現在の語を駆動（変化したときだけ） */
uint16_t w = busmock_core_current_word();
if (w!= driven_word)
{
bus_drive_word(w);
driven_word = w;
}

/* IRQ2：出せる間だけ立てる（TODO(P-13)：フラグ兼用） */
bool want_irq = busmock_core_word_available();
if (want_irq!= irq_asserted)
{
bus_drive_irq2(want_irq);
irq_asserted = want_irq;
}

bool rd = bus_rd_active();
if (rd &&!rd_prev)
{
/* RD立ち下がり：アドレスを確定させる */
const busmock_params_t * p = busmock_core_params();
addr_latched = ((bus_read_addr() & 0x3FFFu) ==
(uint16_t) (p->read_addr & 0x3FFFu)); /* TODO(P-14) */
if (addr_latched && (p->resp_delay_cnt!= 0u))
{
dwt_spin_cycles(p->resp_delay_cnt); /* TODO(P-18) */
}
}
else if (!rd && rd_prev)
{
/* RD立ち上がり：読み取り完了 */
if (addr_latched)
{
uint32_t now_ms =
(uint32_t) (xTaskGetTickCount() * portTICK_PERIOD_MS);
busmock_core_on_word_read(now_ms);
driven_word = 0xFFFFu; /* 次語の提示を強制する */
}
addr_latched = false;
}
rd_prev = rd;
}
}

/* ------------------------------------------------------------------ */
/* ボード初期化 */
/* ------------------------------------------------------------------ */

void bus_board_init(void)
{
/* SDRAM（CustomBSP）。蓄積バッファの実体は g_msg_buffer */
bsp_sdram_init();

/* DWTサイクロカウンタ有効化（遅延・期限計測用） */
CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
DWT->CYCCNT = 0u;

/* 初期レベル：データバスは0、IRQ2は解除、HC応答はLow */
bus_drive_word(0x0000u);
R_PORT8->PODR &= ~(PIN_IRQ2_OUT_MASK | PIN_HC_RESP_MASK);

/* セクタ通知GPT：開いて初期波形を反映し、開始する。
* パラメータ設定（SET_PARAM_*）で周期が変われば net スレッドが
* bus_board_apply_waveform_params() で反映し直す。 */
g_applied_period_cnt = 0u;
g_applied_pulse_cnt = 0u;
if (R_GPT_Open(&g_timer0_ctrl, &g_timer0_cfg) == FSP_SUCCESS)
{
bus_board_apply_waveform_params();
(void) R_GPT_Start(&g_timer0_ctrl);
}

/* ヘルスチェック要求の外部割込み：開いて有効化する。
* インスタンス g_external_irq_hc は FSP 側で用意する（冒頭TODO）。 */
if (R_ICU_ExternalIrq_Open(&g_external_irq_hc_ctrl,
&g_external_irq_hc_cfg) == FSP_SUCCESS)
{
(void) R_ICU_ExternalIrq_Enable(&g_external_irq_hc_ctrl);
}
}
