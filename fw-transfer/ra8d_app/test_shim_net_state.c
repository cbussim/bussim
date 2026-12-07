/*
 * test_shim_net_state.c -- UDP シムのネットワーク起動状態の
 * ホスト試験（失敗注入、2026-11-15 r9）
 *
 * 目的：ra8d_udp_shim_start() の成功が「受信タスクを生成
 * できた」ことではなく「ソケット生成・bind が完了して
 * UDP ポートが待ち受け状態（LISTENING）にある」ことを
 * 意味するようになったことを確認する。旧実装では受信
 * タスク内のソケット生成・bind 失敗が起動側から見えず、
 * 起動成功と誤認し得た。
 *
 * 置き換えの範囲（媒体境界の置換えであり、正直に明記する）：
 * FreeRTOS カーネルと FreeRTOS+TCP のソケット API は
 * shim_host_stubs/ のスタブヘッダ＋本ファイルのモックに
 * 置き換える。対象はシム本体（ra8d_udp_shim.c の実コード）
 * であり、状態管理・有界待ち・失敗の保持は実コードを通す。
 * 実ネットワークや実スタックの動作は本試験の対象外。
 *
 * ケース（各ケースは子プロセスで独立に実行する。シムの
 * 静的状態をケース間で初期状態に戻すため）：
 *   ok       ネットワーク確立済み＋ソケット・bind 成功
 *            → start は 0、状態 LISTENING、glue_init 起動
 *   socket   FreeRTOS_socket が無効値を返す
 *            → start は -2、状態 FAILED、失敗箇所 SOCKET、
 *              保持値 -1
 *   bind     FreeRTOS_bind が -98（-pdFREERTOS_ERRNO_EADDRINUSE
 *            相当の注入値）を返す
 *            → start は -2、状態 FAILED、失敗箇所 BIND、
 *              保持値 -98（戻り値がそのまま保持されること）
 *   noup     ネットワークが確立しない
 *            → start は -3（有界待ちの時間切れ）、状態は
 *              WAITING のままで、wait_ticks が増え続ける
 *              ことを2回の読み出しで確認する
 *   taskfail xTaskCreate が失敗する
 *            → start は -1、状態 NOT_STARTED のまま
 *   dest     送信先の固定 (A-4)：BEGIN でないフレームでは
 *            送信先は決まらず、セッション中の別送信元の
 *            BEGIN では送信先は動かず、セッションが閉じた
 *            後の BEGIN で初めて移る
 *
 * ビルド（fw-transfer/ra8d_app/ で）：
 *   gcc -std=c99 -Wall -Wextra -Werror -DRA8D_FSP_GLUE \
 *     -DSHIM_START_WAIT_MS=600 -I shim_host_stubs -I.. \
 *     -I../../fw-engine \
 *     test_shim_net_state.c ra8d_udp_shim.c -pthread
 *   SHIM_START_WAIT_MS の短縮は noup ケースの試験時間の
 *   ためであり、製品既定値は 10000 ms（シム側の定義）。
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sys/wait.h>

#include "ra8d_udp_shim.h"
#include "ra8d_ether_glue.h"
#include "../seqwire.h"

/* スタブヘッダ経由でモックの宣言を取り込む */
#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- モック制御 ---------------- */
static int       mock_network_up      = 1;
static int       mock_socket_fail     = 0;
static BaseType_t mock_bind_rc        = 0;
static int       mock_task_create_fail = 0;
static uint16_t  mock_bound_port_net  = 0;  /* bind で受けたポート（ネットワーク順） */
static int       mock_bind_calls      = 0;

/* ---------------- カーネルモック ---------------- */
TickType_t xTaskGetTickCount(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (TickType_t) (ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}
void vTaskDelay(TickType_t ticks) { usleep((useconds_t) ticks * 1000u); }
void vTaskDelete(TaskHandle_t h) { (void) h; pthread_exit(NULL); }

typedef struct { TaskFunction_t fn; void * param; } tramp_t;
static void * tramp(void * p)
{
    tramp_t * t = (tramp_t *) p;
    t->fn(t->param);
    return NULL;
}
BaseType_t xTaskCreate(TaskFunction_t fn, const char * name,
                       uint32_t stack_words, void * param,
                       UBaseType_t prio, TaskHandle_t * handle)
{
    (void) name; (void) stack_words; (void) prio; (void) handle;
    if (mock_task_create_fail) return pdFAIL;
    tramp_t * t = (tramp_t *) malloc(sizeof(*t));
    if (!t) return pdFAIL;
    t->fn = fn; t->param = param;
    pthread_t th;
    if (pthread_create(&th, NULL, tramp, t) != 0) { free(t); return pdFAIL; }
    pthread_detach(th);
    return pdPASS;
}

/* ---------------- +TCP モック ---------------- */
BaseType_t FreeRTOS_IsNetworkUp(void)
{
    return mock_network_up ? pdTRUE : pdFALSE;
}
uint16_t FreeRTOS_htons(uint16_t us) { return (uint16_t) __builtin_bswap16(us); }
uint16_t FreeRTOS_ntohs(uint16_t us) { return (uint16_t) __builtin_bswap16(us); }

Socket_t FreeRTOS_socket(BaseType_t domain, BaseType_t type, BaseType_t protocol)
{
    (void) domain; (void) type; (void) protocol;
    if (mock_socket_fail) return FREERTOS_INVALID_SOCKET;
    return (Socket_t) (uintptr_t) 0x1000;   /* 妥当な仮ハンドル */
}
BaseType_t FreeRTOS_bind(Socket_t sock, struct freertos_sockaddr const * addr,
                         socklen_t len)
{
    (void) sock; (void) len;
    mock_bind_calls++;
    if (addr) mock_bound_port_net = addr->sin_port;
    return mock_bind_rc;
}
BaseType_t FreeRTOS_setsockopt(Socket_t sock, int32_t level, int32_t optname,
                               const void * value, size_t optlen)
{
    (void) sock; (void) level; (void) optname; (void) value; (void) optlen;
    return 0;
}
/* ---------------- 受信スクリプト／送信捕捉 (dest ケース用) --- */
typedef struct {
    uint32_t ip;          /* sin_address.ulIP_IPv4 の値 */
    uint16_t port_host;   /* ポート（ホスト順） */
    uint8_t  frame[16];
    uint32_t len;
} rx_entry_t;
static rx_entry_t s_rx_script[8];
static volatile int s_rx_n, s_rx_served;
static void mock_rx_push(uint32_t ip, uint16_t port_host,
                         const uint8_t * frame, uint32_t len)
{
    rx_entry_t * e = &s_rx_script[s_rx_n++];
    e->ip = ip; e->port_host = port_host; e->len = len;
    memcpy(e->frame, frame, len);
}
static volatile int s_sendto_calls;
static struct freertos_sockaddr s_sendto_dest;

int32_t FreeRTOS_sendto(Socket_t sock, const void * buf, size_t len,
                        BaseType_t flags, const struct freertos_sockaddr * dest,
                        socklen_t dest_len)
{
    (void) sock; (void) buf; (void) flags; (void) dest_len;
    s_sendto_calls++;
    if (dest != NULL) s_sendto_dest = *dest;
    return (int32_t) len;
}

static volatile int s_arp_request_calls;
void FreeRTOS_OutputARPRequest(uint32_t ulIPAddress)
{
    (void) ulIPAddress;
    s_arp_request_calls++;
}
int32_t FreeRTOS_recvfrom(ConstSocket_t sock, void * buf, size_t len,
                          BaseType_t flags, struct freertos_sockaddr * from,
                          socklen_t * from_len)
{
    (void) sock; (void) len; (void) flags;
    if (s_rx_served < s_rx_n) {
        const rx_entry_t * e = &s_rx_script[s_rx_served++];
        memcpy(buf, e->frame, e->len);
        from->sin_family = FREERTOS_AF_INET4;
        from->sin_port = FreeRTOS_htons(e->port_host);
        from->sin_address.ulIP_IPv4 = e->ip;
        if (from_len != NULL) *from_len = (socklen_t) sizeof(*from);
        return (int32_t) e->len;
    }
    usleep(5000);   /* 受信タイムアウト相当：データなしで戻る */
    return -1;
}

/* ---------------- グルー／バックエンドのスタブ ---------------- */
static int s_glue_init_calls;
static int s_glue_poll_calls;
void glue_init(void) { s_glue_init_calls++; }
/* セッションの模擬 (A-4)：最初の BEGIN の送信元をセッション
 * peer として採用し、以後は動かさない（アプリ核の規律） */
static volatile int      s_stub_session;
static volatile uint32_t s_stub_session_token;
int glue_session_peer(uint32_t * token_out)
{
    if (!s_stub_session) return 0;
    if (token_out != NULL) *token_out = s_stub_session_token;
    return 1;
}
static void mock_glue_close_session(void) { s_stub_session = 0; }
void glue_rx_frame(const uint8_t * frame, uint32_t len)
{
    if (len >= 6 && frame[2] == SEQ_TYPE_SEQ &&
        frame[5] == SEQ_SUB_BEGIN && !s_stub_session) {
        s_stub_session = 1;
        s_stub_session_token = glue_last_peer_token();
    }
}
void glue_poll(void) { s_glue_poll_calls++; }
uint64_t backend_ra8d_now_counts(void) { return 0; }

/* ---------------- ケース ---------------- */
static int case_ok(void)
{
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_OK, "start rc=%d, want 0", rc);
    ra8d_udp_shim_status_t st;
    ra8d_udp_shim_status(&st);
    CHECK(st.state == SHIM_NET_LISTENING, "state=%d, want LISTENING", st.state);
    CHECK(st.fail_step == SHIM_NET_FAIL_NONE, "fail_step=%d, want NONE", st.fail_step);
    CHECK(s_glue_init_calls == 1, "glue_init calls=%d, want 1", s_glue_init_calls);
    CHECK(mock_bind_calls == 1, "bind calls=%d, want 1", mock_bind_calls);
    CHECK(FreeRTOS_ntohs(mock_bound_port_net) == 5000,
          "bound port=%u, want 5000", FreeRTOS_ntohs(mock_bound_port_net));
    usleep(60000);
    CHECK(s_glue_poll_calls > 0, "rx loop not running (glue_poll=%d)", s_glue_poll_calls);
    return s_failed;
}

static int case_socket(void)
{
    mock_socket_fail = 1;
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_ERR_FAILED, "start rc=%d, want -2", rc);
    ra8d_udp_shim_status_t st;
    ra8d_udp_shim_status(&st);
    CHECK(st.state == SHIM_NET_FAILED, "state=%d, want FAILED", st.state);
    CHECK(st.fail_step == SHIM_NET_FAIL_SOCKET, "fail_step=%d, want SOCKET", st.fail_step);
    CHECK(st.fail_value == -1, "fail_value=%d, want -1", (int) st.fail_value);
    CHECK(s_glue_init_calls == 0, "glue_init must not run");
    return s_failed;
}

static int case_bind(void)
{
    mock_bind_rc = -98;  /* -pdFREERTOS_ERRNO_EADDRINUSE 相当の注入値 */
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_ERR_FAILED, "start rc=%d, want -2", rc);
    ra8d_udp_shim_status_t st;
    ra8d_udp_shim_status(&st);
    CHECK(st.state == SHIM_NET_FAILED, "state=%d, want FAILED", st.state);
    CHECK(st.fail_step == SHIM_NET_FAIL_BIND, "fail_step=%d, want BIND", st.fail_step);
    CHECK(st.fail_value == -98, "fail_value=%d, want -98 (preserved)", (int) st.fail_value);
    CHECK(s_glue_init_calls == 0, "glue_init must not run");
    return s_failed;
}

static int case_noup(void)
{
    mock_network_up = 0;
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_ERR_TIMEOUT, "start rc=%d, want -3", rc);
    ra8d_udp_shim_status_t st1, st2;
    ra8d_udp_shim_status(&st1);
    CHECK(st1.state == SHIM_NET_WAITING, "state=%d, want WAITING", st1.state);
    CHECK(st1.wait_ticks > 0, "wait_ticks=%u, want >0", st1.wait_ticks);
    usleep(200000);
    ra8d_udp_shim_status(&st2);
    CHECK(st2.state == SHIM_NET_WAITING, "state=%d, want WAITING (still)", st2.state);
    CHECK(st2.wait_ticks > st1.wait_ticks,
          "wait_ticks not advancing: %u -> %u", st1.wait_ticks, st2.wait_ticks);
    CHECK(s_glue_init_calls == 0, "glue_init must not run");
    return s_failed;
}

static int case_taskfail(void)
{
    mock_task_create_fail = 1;
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_ERR_TASK, "start rc=%d, want -1", rc);
    ra8d_udp_shim_status_t st;
    ra8d_udp_shim_status(&st);
    CHECK(st.state == SHIM_NET_NOT_STARTED, "state=%d, want NOT_STARTED", st.state);
    return s_failed;
}

/* dest (A-4)：送信先はセッション送信元だけに固定される */
static int wait_served(int n)
{
    for (int i = 0; i < 300; i++) {
        if (s_rx_served >= n) { usleep(50000); return 1; }
        usleep(5000);
    }
    return 0;
}
static int case_dest(void)
{
    static const uint8_t begin_f[6] =
        { 0xAA, 0x55, SEQ_TYPE_SEQ, 0, 0, SEQ_SUB_BEGIN };
    static const uint8_t start_f[6] =
        { 0xAA, 0x55, SEQ_TYPE_START, 0, 0, 0 };
    const uint32_t IP_A = 0x0A000001u, IP_B = 0x0A000002u,
                   IP_C = 0x0A000003u;
    uint8_t probe[4] = { 1, 2, 3, 4 };
    /* セッション前：BEGIN でないフレームでは送信先は決まらない */
    mock_rx_push(IP_C, 5000, start_f, sizeof(start_f));
    int rc = ra8d_udp_shim_start();
    CHECK(rc == SHIM_START_OK, "dest: start rc=%d, want 0", rc);
    CHECK(wait_served(1), "dest: first frame consumed");
    CHECK(glue_udp_send(probe, sizeof(probe)) != 0,
          "dest: no destination before BEGIN");
    CHECK(s_sendto_calls == 0, "dest: sendto must not fire before BEGIN");
    /* A の BEGIN でセッションと送信先が A に固定される */
    mock_rx_push(IP_A, 5000, begin_f, sizeof(begin_f));
    CHECK(wait_served(2), "dest: A BEGIN consumed");
    CHECK(glue_udp_send(probe, sizeof(probe)) == 0,
          "dest: send after A BEGIN");
    CHECK(s_sendto_dest.sin_address.ulIP_IPv4 == IP_A,
          "dest: destination is A");
    /* セッション中の B の BEGIN では送信先は動かない (A-4) */
    mock_rx_push(IP_B, 5000, begin_f, sizeof(begin_f));
    CHECK(wait_served(3), "dest: B BEGIN consumed");
    CHECK(glue_udp_send(probe, sizeof(probe)) == 0,
          "dest: send after B BEGIN");
    CHECK(s_sendto_dest.sin_address.ulIP_IPv4 == IP_A,
          "dest: destination stays A during session (A-4)");
    /* セッションが閉じた後の B の BEGIN では B へ移る */
    mock_glue_close_session();
    mock_rx_push(IP_B, 5000, begin_f, sizeof(begin_f));
    CHECK(wait_served(4), "dest: B BEGIN after close consumed");
    CHECK(glue_udp_send(probe, sizeof(probe)) == 0,
          "dest: send after close");
    CHECK(s_sendto_dest.sin_address.ulIP_IPv4 == IP_B,
          "dest: destination moves to B after session close");
    return s_failed;
}

typedef int (*case_fn)(void);
static const struct { const char * name; case_fn fn; } s_cases[] =
{
    { "ok",       case_ok },
    { "socket",   case_socket },
    { "bind",     case_bind },
    { "noup",     case_noup },
    { "taskfail", case_taskfail },
    { "dest",     case_dest },
};

int main(int argc, char ** argv)
{
    if (argc > 1) {
        for (size_t i = 0; i < sizeof(s_cases) / sizeof(s_cases[0]); i++) {
            if (strcmp(argv[1], s_cases[i].name) == 0) {
                int f = s_cases[i].fn();
                printf("CASE %s: %s (%d checks, %d failed)\n",
                       s_cases[i].name, f ? "FAIL" : "PASS", s_checks, f);
                return f ? 1 : 0;
            }
        }
        printf("unknown case: %s\n", argv[1]);
        return 2;
    }
    /* 引数なし：ケースごとに子プロセスで実行し集計する */
    int total_failed = 0;
    for (size_t i = 0; i < sizeof(s_cases) / sizeof(s_cases[0]); i++) {
        pid_t pid = fork();
        if (pid == 0) {
            execl("/proc/self/exe", "test_shim_net_state", s_cases[i].name,
                  (char *) NULL);
            _exit(2);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) total_failed++;
    }
    printf("== Summary: %zu cases, %d failed\n",
           sizeof(s_cases) / sizeof(s_cases[0]), total_failed);
    return total_failed ? 1 : 0;
}
