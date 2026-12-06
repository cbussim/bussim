/*
 * busmock_crc.h - CRC-16/CCITT（ハード非依存）
 *
 * protocol.md v0.3 のフレーム用。初期値 0xFFFF、生成多項式 0x1021、
 * 種別〜ペイロード末尾に適用し、結果を little-endian で付ける。
 * PCアプリ（pc-app/busmock.py の crc16_ccitt）と同一方式であることを
 * 確認済み（2026-11-11）。
 */
#ifndef BUSMOCK_CRC_H
#define BUSMOCK_CRC_H

#include <stdint.h>

uint16_t busmock_crc16_ccitt(const uint8_t * p_data, uint32_t length);

#endif /* BUSMOCK_CRC_H */
