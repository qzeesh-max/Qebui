/*
 * Qebui - CRC32C (Castagnoli) and T10-DIF CRC-16 Implementation
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dsa_internal.h"

static uint8_t reverse_byte(uint8_t b)
{
    b = (uint8_t)(((b & 0x55u) << 1) | ((b & 0xAAu) >> 1));
    b = (uint8_t)(((b & 0x33u) << 2) | ((b & 0xCCu) >> 2));
    b = (uint8_t)(((b & 0x0Fu) << 4) | ((b & 0xF0u) >> 4));
    return b;
}

static uint32_t reverse_u32(uint32_t v)
{
    return ((uint32_t)reverse_byte((uint8_t)(v & 0xFFu)) << 24) |
           ((uint32_t)reverse_byte((uint8_t)((v >> 8) & 0xFFu)) << 16) |
           ((uint32_t)reverse_byte((uint8_t)((v >> 16) & 0xFFu)) << 8) |
           ((uint32_t)reverse_byte((uint8_t)((v >> 24) & 0xFFu)));
}

/*
 * Standard MSB-first CRC32C polynomial 0x1EDC6F41.
 * Matches Intel DSA specification & Intel DML ref implementation.
 */
#define QEBUI_CRC32C_POLY 0x1EDC6F41u
#define QEBUI_DIF_POLY    0x8BB7u

static uint32_t crc32c_table_normal[256];
static uint32_t crc32c_table_refl[256];
static bool crc32c_tables_init = false;

static void init_crc32c_tables(void)
{
    if (crc32c_tables_init) {
        return;
    }
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t crc = i << 24;
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ QEBUI_CRC32C_POLY) : (crc << 1);
        }
        crc32c_table_normal[i] = crc;

        uint32_t rc = ((uint32_t)reverse_byte((uint8_t)i)) << 24;
        for (int bit = 0; bit < 8; bit++) {
            rc = (rc & 0x80000000u) ? ((rc << 1) ^ QEBUI_CRC32C_POLY) : (rc << 1);
        }
        crc32c_table_refl[i] = rc;
    }
    crc32c_tables_init = true;
}

uint32_t qebui_crc32c_compute(const uint8_t *data, size_t len, uint32_t seed,
                              bool bypass_inv_ref, bool bypass_data_ref)
{
    init_crc32c_tables();

    /*
     * Per Intel DSA Architecture Specification:
     *   - Default (bypass_inv_ref == false): invert & bit-reflect seed before
     *     feeding MSB-first Castagnoli CRC32C, then bit-reflect & invert result.
     *   - Default (bypass_data_ref == false): bit-reflect each input byte
     *     (yielding standard RFC 3720 / iSCSI / SSE4.2 CRC32C).
     *   - When both bypass flags are true: raw MSB-first CRC32C (no reflection/inversion).
     */
    uint32_t crc = bypass_inv_ref ? seed : reverse_u32(~seed);

    if (bypass_data_ref) {
        for (size_t i = 0; i < len; i++) {
            uint8_t idx = (uint8_t)((crc >> 24) ^ data[i]);
            crc = (crc << 8) ^ crc32c_table_normal[idx];
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            uint8_t idx = (uint8_t)((crc >> 24) ^ reverse_byte(data[i]));
            crc = (crc << 8) ^ crc32c_table_normal[idx];
        }
    }

    return bypass_inv_ref ? crc : ~reverse_u32(crc);
}

/*
 * T10-DIF 16-bit CRC (polynomial 0x8BB7, MSB-first).
 */
uint16_t qebui_dif_crc16(const uint8_t *data, size_t len, uint16_t seed)
{
    uint16_t crc = seed;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ QEBUI_DIF_POLY)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
