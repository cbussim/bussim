/* ホスト試験用スタブ（test_shim_net_state.c 専用） */
#ifndef INC_FREERTOS_IP_H
#define INC_FREERTOS_IP_H
#include "FreeRTOS.h"
BaseType_t FreeRTOS_IsNetworkUp(void);
uint16_t FreeRTOS_htons(uint16_t us);
uint16_t FreeRTOS_ntohs(uint16_t us);
#endif
