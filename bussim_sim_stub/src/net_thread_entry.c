/*
 * net_thread_entry.c -- e2 studio 正式ビルド用アダプタ（新規ファイル）
 *
 * 役割：FSP コンフィギュレータが生成するスレッド（ベンダ
 * サンプルの net_thread）のエントリから、模擬本体の起動
 * 経路（src/hal_entry.c の sim_thread_create）を 1 回だけ
 * 起動し、自スレッドは終了する。
 *
 * 生成 main.c はコンフィギュレータのスレッド生成とスケ
 * ジューラ開始までを行うため、r11 の src/main.c（生成
 * main の手書き複製）は正式ビルドでは使用しない。本ファ
 * イルがその接続点を置き換える。sim_thread_create 以降の
 * 起動順序・エラー伝播は r11 の hal_entry.c のまま変わら
 * ない。
 *
 * net_thread のスタックは「起動して自滅するだけ」に必要
 * な量で足りる。コンフィギュレータで 2048（バイト）に
 * 設定すること（手順書 STEP 6）。サンプルの初期値 4096
 * のままでも動作上の問題はないが、RAM 使用量がその分
 * 増える（手順書の期待値表を参照）。
 */
#include "FreeRTOS.h"
#include "task.h"
#include "net_thread.h"

/* src/hal_entry.c（r11）が定義する起動関数 */
extern void sim_thread_create(void);

void net_thread_entry(void * pvParameters)
{
    (void) pvParameters;

    sim_thread_create();

    /* 起動スレッド（hal_entry 側）は生成済み。以後は不要な
     * ので自スレッドを削除する */
    vTaskDelete(NULL);

    /* ここには到達しない */
    for (;;)
    {
    }
}
