/*
 * Qebui - Behavioral Host Test for VirtualBox PDM PCIe Device Adapter
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_spec.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PDMDEVINS {
    void    *pvInstanceData;
    uint8_t *pMockRam;
    size_t   cbMockRam;
    uint32_t cMsixRaised;
    uint16_t uLastMsixVec;
} PDMDEVINS;
typedef PDMDEVINS *PPDMDEVINS;
typedef uint64_t RTGCPHYS;

extern size_t qebui_vbox_dsa_instance_size(void);
extern int    qebui_vbox_dsa_construct(PPDMDEVINS pDevIns);
extern void   qebui_vbox_dsa_destruct(PPDMDEVINS pDevIns);
extern void   qebui_vbox_dsa_reset(PPDMDEVINS pDevIns);
extern int    qebui_vbox_bar0_read(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                                   void *pv, unsigned cb);
extern int    qebui_vbox_bar0_write(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                                    void const *pv, unsigned cb);
extern int    qebui_vbox_bar2_write(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                                    void const *pv, unsigned cb);

#define RAM_SIZE (1024u * 1024u)

static uint32_t bar0_r32(PPDMDEVINS dev, uint64_t off)
{
    uint32_t v = 0;
    assert(qebui_vbox_bar0_read(dev, NULL, off, &v, 4) == 0);
    return v;
}

static void bar0_w32(PPDMDEVINS dev, uint64_t off, uint32_t v)
{
    assert(qebui_vbox_bar0_write(dev, NULL, off, &v, 4) == 0);
}

static qebui_dsa_hw_desc_t make_desc(uint8_t opcode, uint64_t comp_addr)
{
    qebui_dsa_hw_desc_t d;
    memset(&d, 0, sizeof(d));
    d.flags_opcode = ((uint32_t)opcode << 24) | QEBUI_OP_FLAG_CRAV | QEBUI_OP_FLAG_RCR;
    d.completion_addr = comp_addr;
    return d;
}

static const qebui_dsa_comp_rec_t *get_comp(const uint8_t *ram, uint64_t addr)
{
    return (const qebui_dsa_comp_rec_t *)(ram + addr);
}

int main(void)
{
    uint8_t *ram = (uint8_t *)calloc(1, RAM_SIZE);
    assert(ram != NULL);

    void *inst = calloc(1, qebui_vbox_dsa_instance_size());
    assert(inst != NULL);

    PDMDEVINS dev;
    memset(&dev, 0, sizeof(dev));
    dev.pvInstanceData = inst;
    dev.pMockRam = ram;
    dev.cbMockRam = RAM_SIZE;

    assert(qebui_vbox_dsa_construct(&dev) == 0);
    assert(bar0_r32(&dev, QEBUI_REG_VER) == QEBUI_DSA_VER_2_0);

    /* Enable device, WQ0 (dedicated, PASID_EN=1, PASID=5), and WQ1 (dedicated, non-PASID) */
    bar0_w32(&dev, QEBUI_REG_CMD, QEBUI_CMD_ENABLE_DEVICE << 20);
    assert((bar0_r32(&dev, QEBUI_REG_GENSTS) & 3u) == QEBUI_DEV_STATE_ENABLED);

    bar0_w32(&dev, QEBUI_WQCFG_OFFSET + 0, 16);
    bar0_w32(&dev, QEBUI_WQCFG_OFFSET + 8, (1u << 28) | (5u << 8) | QEBUI_WQ_MODE_DEDICATED);
    bar0_w32(&dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 0u);

    bar0_w32(&dev, QEBUI_WQCFG_OFFSET + 64 + 0, 16);
    bar0_w32(&dev, QEBUI_WQCFG_OFFSET + 64 + 8, QEBUI_WQ_MODE_DEDICATED);
    bar0_w32(&dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 1u);

    const uint64_t comp_addr = 0x1000;
    const uint64_t src_addr  = 0x2000;
    const uint64_t dst_addr  = 0x8000;

    /* 1. Atomic 64B DWQ MEMMOVE on WQ1 */
    for (uint32_t i = 0; i < 4096; i++) {
        ram[src_addr + i] = (uint8_t)((i * 17u + 3u) & 0xFFu);
    }
    memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    qebui_dsa_hw_desc_t d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 4096;
    assert(qebui_vbox_bar2_write(&dev, NULL, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d)) == 0);
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(ram + src_addr, ram + dst_addr, 4096) == 0);

    /* 2. Streamed 8x8B DWQ MEMFILL on WQ1 */
    memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    memset(ram + dst_addr, 0, 64);
    d = make_desc(QEBUI_DSA_OP_MEMFILL, comp_addr);
    d.src_addr = 0xA5A5A5A55A5A5A5AULL;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    const uint8_t *raw = (const uint8_t *)&d;
    for (int i = 0; i < 8; i++) {
        assert(qebui_vbox_bar2_write(&dev, NULL,
                                     QEBUI_DSA_WQ_PORTAL_STRIDE + (uint64_t)(i * 8),
                                     raw + i * 8, 8) == 0);
    }
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    uint64_t w0 = 0;
    memcpy(&w0, ram + dst_addr, sizeof(w0));
    assert(w0 == 0xA5A5A5A55A5A5A5AULL);

    /* 3. COPY_CRC ("123456789" -> 0xE3069283) with RCI MSI-X */
    memcpy(ram + src_addr, "123456789", 9);
    memset(ram + dst_addr, 0, 16);
    memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    d = make_desc(QEBUI_DSA_OP_COPY_CRC, comp_addr);
    d.flags_opcode |= QEBUI_OP_FLAG_RCI;
    d.int_handle = 3;
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 9;
    assert(qebui_vbox_bar2_write(&dev, NULL, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d)) == 0);
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert((uint32_t)get_comp(ram, comp_addr)->op.crc_val == 0xE3069283u);
    assert(memcmp(ram + dst_addr, "123456789", 9) == 0);
    assert(dev.cMsixRaised == 1);
    assert(dev.uLastMsixVec == 3);

    /* 4. Out-of-bounds DMA reports PAGE_FAULT_NOBOF */
    memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = RAM_SIZE + 0x1000;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    assert(qebui_vbox_bar2_write(&dev, NULL, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d)) == 0);
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_PAGE_FAULT_NOBOF);
    assert(get_comp(ram, comp_addr)->fault_addr == RAM_SIZE + 0x1000);

    /* 5. PASID-enabled WQ0 must reject DMA (-EFAULT) and record SWERR */
    memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    assert(qebui_vbox_bar2_write(&dev, NULL, 0, &d, sizeof(d)) == 0);
    assert(get_comp(ram, comp_addr)->status == 0);
    assert((bar0_r32(&dev, QEBUI_REG_SWERR) & QEBUI_SWERR_VALID) != 0);

    /* 6. Reset returns device to disabled state */
    qebui_vbox_dsa_reset(&dev);
    assert((bar0_r32(&dev, QEBUI_REG_GENSTS) & 3u) == QEBUI_DEV_STATE_DISABLED);

    qebui_vbox_dsa_destruct(&dev);
    free(inst);
    free(ram);
    printf("PASS: test_vbox_adapter\n");
    return 0;
}
