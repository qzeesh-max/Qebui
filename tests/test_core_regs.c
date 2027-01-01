/*
 * Qebui - Core Register & Command State Machine Tests
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_device.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct test_ctx {
    uint32_t msix_count;
    uint16_t last_vec;
} test_ctx_t;

static void on_msix(void *opaque, uint16_t vec)
{
    test_ctx_t *ctx = (test_ctx_t *)opaque;
    ctx->msix_count++;
    ctx->last_vec = vec;
}

static uint32_t make_cmd(uint32_t cmd, uint32_t operand, bool int_req)
{
    return (operand & 0xFFFFFu) | ((cmd & 0x1Fu) << 20) | (int_req ? (1u << 31) : 0u);
}

int main(void)
{
    test_ctx_t ctx = { 0 };
    qebui_dsa_config_t cfg;
    qebui_dsa_default_config(&cfg);
    qebui_dsa_host_ops_t ops = { .trigger_msix = on_msix };

    qebui_dsa_device_t *dev = qebui_dsa_create(&cfg, &ops, &ctx);
    assert(dev != NULL);

    /* Version & capability checks */
    assert(qebui_dsa_bar0_read(dev, QEBUI_REG_VER, 4) == QEBUI_DSA_VER_2_0);
    uint64_t gencap = qebui_dsa_bar0_read(dev, QEBUI_REG_GENCAP, 8);
    assert((gencap >> 1) & 1);   /* overlap_copy */
    assert((gencap >> 31) & 1);  /* config_en */

    uint64_t wqcap = qebui_dsa_bar0_read(dev, QEBUI_REG_WQCAP, 8);
    assert((wqcap & 0xFFFFu) == 128);
    assert(((wqcap >> 16) & 0xFFu) == 8);
    assert(((wqcap >> 24) & 0xFu) == 1); /* 1 << (1 + 5) = 64B wqcfg */
    assert((wqcap >> 48) & 1);           /* shared_mode */
    assert((wqcap >> 49) & 1);           /* dedicated_mode */
    assert((wqcap >> 54) & 1);           /* op_config */

    /* Table offsets */
    uint64_t t0 = qebui_dsa_bar0_read(dev, QEBUI_REG_TABLE_OFFSET, 8);
    assert((t0 & 0xFFFFu) * QEBUI_TABLE_MULT == QEBUI_GRPCFG_OFFSET);
    assert(((t0 >> 16) & 0xFFFFu) * QEBUI_TABLE_MULT == QEBUI_WQCFG_OFFSET);
    assert(((t0 >> 32) & 0xFFFFu) * QEBUI_TABLE_MULT == QEBUI_MSIX_PERM_OFFSET);

    /* Enable device with interrupt request */
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, make_cmd(QEBUI_CMD_ENABLE_DEVICE, 0, true), 4);
    assert(qebui_dsa_bar0_read(dev, QEBUI_REG_CMDSTS, 4) == 0);
    assert(qebui_dsa_get_device_state(dev) == QEBUI_DEV_STATE_ENABLED);
    assert((qebui_dsa_bar0_read(dev, QEBUI_REG_INTCAUSE, 4) & QEBUI_INTC_CMD) != 0);
    assert(ctx.msix_count == 1 && ctx.last_vec == 0);

    /* W1C INTCAUSE */
    qebui_dsa_bar0_write(dev, QEBUI_REG_INTCAUSE, QEBUI_INTC_CMD, 4);
    assert(qebui_dsa_bar0_read(dev, QEBUI_REG_INTCAUSE, 4) == 0);

    /* Configure WQ 0 size = 16, mode = shared, enable WQ 0 */
    qebui_dsa_bar0_write(dev, QEBUI_WQCFG_OFFSET + 0, 16, 4);
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, make_cmd(QEBUI_CMD_ENABLE_WQ, 0, false), 4);
    assert((qebui_dsa_bar0_read(dev, QEBUI_REG_CMDSTS, 4) & 0xFFu) == QEBUI_CMDSTS_SUCCESS);
    assert(qebui_dsa_get_wq_state(dev, 0) == QEBUI_WQ_STATE_ENABLED);

    /* Disable WQ 0 uses bitmask operand BIT(0) */
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, make_cmd(QEBUI_CMD_DISABLE_WQ, 1u << 0, false), 4);
    assert((qebui_dsa_bar0_read(dev, QEBUI_REG_CMDSTS, 4) & 0xFFu) == QEBUI_CMDSTS_SUCCESS);
    assert(qebui_dsa_get_wq_state(dev, 0) == QEBUI_WQ_STATE_DISABLED);

    /* Request MSI-X interrupt handle for WQ 2 (index 3) */
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, make_cmd(QEBUI_CMD_REQUEST_INT_HANDLE, 3, false), 4);
    uint32_t sts = (uint32_t)qebui_dsa_bar0_read(dev, QEBUI_REG_CMDSTS, 4);
    assert((sts & 0xFFu) == QEBUI_CMDSTS_SUCCESS);
    assert(((sts >> QEBUI_CMDSTS_RES_SHIFT) & 0xFFFFu) == 3u);

    /* Reset clears state back to disabled */
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, make_cmd(QEBUI_CMD_RESET_DEVICE, 0, false), 4);
    assert(qebui_dsa_get_device_state(dev) == QEBUI_DEV_STATE_DISABLED);

    qebui_dsa_destroy(dev);
    printf("PASS: test_core_regs\n");
    return 0;
}
