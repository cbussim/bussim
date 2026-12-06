/*
 * busmock_crc.c - CRC-16/CCITT 実装（ハード非依存、テーブルなし）
 */
#include "busmock_crc.h"

uint16_t busmock_crc16_ccitt(const uint8_t * p_data, uint32_t length)
{
    uint16_t crc = 0xFFFFu;

    while (length-- > 0u)
    {
        crc = (uint16_t) (crc ^ ((uint16_t) (*p_data++) << 8));
        for (int i = 0; i < 8; i++)
        {
            crc = (crc & 0x8000u) ? (uint16_t) ((crc << 1) ^ 0x1021u)
                                  : (uint16_t) (crc << 1);
        }
    }
    return crc;
}
