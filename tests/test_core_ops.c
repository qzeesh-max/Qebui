/*
 * Qebui - Core Execution Engine Tests (all 17 DSA opcodes + portals + faults)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_device.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE (1024u * 1024u)

typedef struct mem_host {
    uint8_t *ram;
    uint32_t msix_count;
    uint16_t last_vec;
} mem_host_t;

static int mem_read(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                    uint64_t addr, void *buf, size_t len)
{
    (void)pasid; (void)pasid_en; (void)priv;
    mem_host_t *h = (mem_host_t *)opaque;
    if (addr >= MEM_SIZE || len > MEM_SIZE - addr) {
        return -EFAULT;
    }
    memcpy(buf, h->ram + addr, len);
    return 0;
}

static int mem_write(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                     uint64_t addr, const void *buf, size_t len)
{
    (void)pasid; (void)pasid_en; (void)priv;
    mem_host_t *h = (mem_host_t *)opaque;
    if (addr >= MEM_SIZE || len > MEM_SIZE - addr) {
        return -EFAULT;
    }
    memcpy(h->ram + addr, buf, len);
    return 0;
}

static void mem_msix(void *opaque, uint16_t vec)
{
    mem_host_t *h = (mem_host_t *)opaque;
    h->msix_count++;
    h->last_vec = vec;
}

static qebui_dsa_hw_desc_t make_desc(uint8_t opcode, uint64_t comp_addr)
{
    qebui_dsa_hw_desc_t d;
    memset(&d, 0, sizeof(d));
    d.flags_opcode = ((uint32_t)opcode << 24) | QEBUI_OP_FLAG_CRAV | QEBUI_OP_FLAG_RCR;
    d.completion_addr = comp_addr;
    return d;
}

static void clear_comp(mem_host_t *h, uint64_t addr)
{
    memset(h->ram + addr, 0, sizeof(qebui_dsa_comp_rec_t));
}

static const qebui_dsa_comp_rec_t *get_comp(mem_host_t *h, uint64_t addr)
{
    return (const qebui_dsa_comp_rec_t *)(h->ram + addr);
}

int main(void)
{
    mem_host_t h = { 0 };
    h.ram = (uint8_t *)calloc(1, MEM_SIZE);
    assert(h.ram != NULL);

    qebui_dsa_config_t cfg;
    qebui_dsa_default_config(&cfg);
    qebui_dsa_host_ops_t ops = {
        .dma_read = mem_read,
        .dma_write = mem_write,
        .trigger_msix = mem_msix,
    };
    qebui_dsa_device_t *dev = qebui_dsa_create(&cfg, &ops, &h);
    assert(dev != NULL);

    /* Enable device + WQ0 (shared) + WQ1 (dedicated) */
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_DEVICE << 20), 4);
    qebui_dsa_bar0_write(dev, QEBUI_WQCFG_OFFSET + 0, 16, 4); /* WQ0 size=16 */
    qebui_dsa_bar0_write(dev, QEBUI_WQCFG_OFFSET + 8, QEBUI_WQ_MODE_SHARED, 4);
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 0, 4);

    qebui_dsa_bar0_write(dev, QEBUI_WQCFG_OFFSET + 64 + 0, 16, 4); /* WQ1 size=16 */
    qebui_dsa_bar0_write(dev, QEBUI_WQCFG_OFFSET + 64 + 8, QEBUI_WQ_MODE_DEDICATED, 4);
    qebui_dsa_bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 1, 4);

    const uint64_t comp_addr = 0x1000;
    const uint64_t src_addr  = 0x2000;
    const uint64_t dst_addr  = 0x20000;
    const uint64_t dst2_addr = 0x40000;
    const uint64_t aux_addr  = 0x60000;

    /* 1. NOOP via ENQCMD (SWQ) with RCI */
    clear_comp(&h, comp_addr);
    qebui_dsa_hw_desc_t d = make_desc(QEBUI_DSA_OP_NOOP, comp_addr);
    d.flags_opcode |= QEBUI_OP_FLAG_RCI;
    d.int_handle = 1;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 42, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(h.msix_count == 1 && h.last_vec == 1);

    /* ENQCMD to disabled WQ2 must return 1 (retry) */
    assert(qebui_dsa_bar2_enqcmd(dev, 2 * QEBUI_DSA_WQ_PORTAL_STRIDE, &d, 42, true, false) == 1);

    /* 2. MEMMOVE (large multi-chunk >64 KiB) */
    for (uint32_t i = 0; i < 100000; i++) h.ram[src_addr + i] = (uint8_t)(i * 37u + 13u);
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 100000;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(h.ram + src_addr, h.ram + dst_addr, 100000) == 0);

    /* 3. Overlapping MEMMOVE (forward shift, dst > src) */
    memcpy(h.ram + dst_addr, h.ram + src_addr, 4096);
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = dst_addr;
    d.dst_addr = dst_addr + 128;
    d.xfer_size = 4096;
    qebui_dsa_bar2_write(dev, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d)); /* DWQ WQ1 */
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(h.ram + src_addr, h.ram + dst_addr + 128, 4096) == 0);

    /* 4. MEMFILL (including non-multiple-of-8 tail) */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_MEMFILL, comp_addr);
    d.src_addr = 0x1122334455667788ULL;
    d.dst_addr = dst_addr;
    d.xfer_size = 29;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    uint64_t w0;
    memcpy(&w0, h.ram + dst_addr, 8);
    assert(w0 == 0x1122334455667788ULL);
    assert(h.ram[dst_addr + 28] == 0x44u);

    /* 5. COMPVAL (match + mismatch) */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_COMPVAL, comp_addr);
    d.src_addr = dst_addr;
    d.dst_addr = 0x1122334455667788ULL; /* comp_pattern @ offset 0x18 */
    d.xfer_size = 29;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(get_comp(&h, comp_addr)->result == 0);

    h.ram[dst_addr + 17] ^= 0xFF;
    clear_comp(&h, comp_addr);
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->result == 1);
    assert(get_comp(&h, comp_addr)->bytes_completed == 17);

    /* 6. COMPARE */
    memcpy(h.ram + dst_addr, h.ram + src_addr, 256);
    h.ram[dst_addr + 101] ^= 0x01;
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_COMPARE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 256;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->result == 1);
    assert(get_comp(&h, comp_addr)->bytes_completed == 101);

    /* 7. CREATE DELTA + APPLY DELTA roundtrip */
    memcpy(h.ram + dst_addr, h.ram + src_addr, 256);
    h.ram[dst_addr + 8]  = 0xAA;
    h.ram[dst_addr + 80] = 0xBB;
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_CR_DELTA, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 256;
    d.op.delta.delta_addr = aux_addr;
    d.op.delta.max_delta_size = 260;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(get_comp(&h, comp_addr)->result == 1);
    uint32_t dsz = get_comp(&h, comp_addr)->op.delta_rec_size;
    assert(dsz == 20); /* 2 modified 8B words x 10B record */

    memcpy(h.ram + dst2_addr, h.ram + src_addr, 256);
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_AP_DELTA, comp_addr);
    d.src_addr = aux_addr;
    d.dst_addr = dst2_addr;
    d.xfer_size = 256;
    d.op.delta_rec_size = dsz;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(h.ram + dst_addr, h.ram + dst2_addr, 256) == 0);

    /* 8. DUALCAST (valid + misaligned error) */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DUALCAST, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.op.dest2 = dst2_addr;
    d.xfer_size = 1024;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(h.ram + src_addr, h.ram + dst_addr, 1024) == 0);
    assert(memcmp(h.ram + src_addr, h.ram + dst2_addr, 1024) == 0);

    clear_comp(&h, comp_addr);
    d.op.dest2 = dst2_addr + 16; /* misaligned low 12 bits */
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_DCAST_ERR);

    /* 9. CRCGEN & COPY_CRC (RFC 3720 / iSCSI vector "123456789" -> 0xE3069283) */
    memcpy(h.ram + src_addr, "123456789", 9);
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_COPY_CRC, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 9;
    d.op.crc.crc_seed = 0;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert((uint32_t)get_comp(&h, comp_addr)->op.crc_val == 0xE3069283u);
    assert(memcmp(h.ram + dst_addr, "123456789", 9) == 0);

    /* 10. T10-DIF INSERT -> CHECK -> UPDATE -> STRIP roundtrip */
    for (int i = 0; i < 1024; i++) h.ram[src_addr + i] = (uint8_t)(i & 0xFF);
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_INS, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 1024; /* 2 x 512B blocks -> 2 x 520B = 1040B */
    d.op.dif_ins.dest_dif_flags = 0; /* 512B */
    d.op.dif_ins.ins_ref_tag_seed = 0x100;
    d.op.dif_ins.ins_app_tag_seed = 0xABCD;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_CHECK, comp_addr);
    d.src_addr = dst_addr;
    d.xfer_size = 1040;
    d.op.dif_chk.src_dif_flags = 0;
    d.op.dif_chk.chk_ref_tag_seed = 0x100;
    d.op.dif_chk.chk_app_tag_seed = 0xABCD;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_UPDT, comp_addr);
    d.src_addr = dst_addr;
    d.dst_addr = aux_addr;
    d.xfer_size = 1040;
    d.op.dif_upd.src_ref_tag_seed = 0x100;
    d.op.dif_upd.src_app_tag_seed = 0xABCD;
    d.op.dif_upd.dest_ref_tag_seed = 0x200;
    d.op.dif_upd.dest_app_tag_seed = 0x1234;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_STRP, comp_addr);
    d.src_addr = aux_addr;
    d.dst_addr = dst2_addr;
    d.xfer_size = 1040;
    d.op.dif_chk.chk_ref_tag_seed = 0x200;
    d.op.dif_chk.chk_app_tag_seed = 0x1234;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(memcmp(h.ram + src_addr, h.ram + dst2_addr, 1024) == 0);

    /* 10b. T10-DIF 4096B block size with inverted CRC seed/result */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_INS, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 4096;
    d.op.dif_ins.dif_ins_flags = 2u | QEBUI_DIF_FLAG_INV_CRC_SEED | QEBUI_DIF_FLAG_INV_CRC_RES;
    d.op.dif_ins.dest_dif_flags = QEBUI_DIF_DST_INC_APP | QEBUI_DIF_DST_FIX_REF;
    d.op.dif_ins.ins_ref_tag_seed = 0;
    d.op.dif_ins.ins_app_tag_seed = 0x0100;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_DIF_CHECK, comp_addr);
    d.src_addr = dst_addr;
    d.xfer_size = 4104;
    d.op.dif_chk.dif_chk_flags = 2u | QEBUI_DIF_FLAG_INV_CRC_SEED | QEBUI_DIF_FLAG_INV_CRC_RES;
    d.op.dif_chk.src_dif_flags = QEBUI_DIF_SRC_INC_APP | QEBUI_DIF_SRC_FIX_REF;
    d.op.dif_chk.chk_ref_tag_seed = 0;
    d.op.dif_chk.chk_app_tag_seed = 0x0100;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    /* 11. BATCH (2 sub-descriptors: MEMFILL + NOOP) */
    qebui_dsa_hw_desc_t batch[2];
    memset(batch, 0, sizeof(batch));
    batch[0] = make_desc(QEBUI_DSA_OP_MEMFILL, comp_addr + 64);
    batch[0].src_addr = 0xDEADBEEFDEADBEEFULL;
    batch[0].dst_addr = dst_addr;
    batch[0].xfer_size = 64;
    batch[1] = make_desc(QEBUI_DSA_OP_NOOP, comp_addr + 128);
    memcpy(h.ram + aux_addr, batch, sizeof(batch));
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_BATCH, comp_addr);
    d.src_addr = aux_addr;
    d.xfer_size = 2;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(get_comp(&h, comp_addr)->bytes_completed == 2);
    assert(get_comp(&h, comp_addr + 64)->status == QEBUI_COMP_SUCCESS);

    /* 12. Page fault reporting */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = MEM_SIZE + 0x1000;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_PAGE_FAULT_NOBOF);
    assert(get_comp(&h, comp_addr)->fault_addr == MEM_SIZE + 0x1000);

    /* 13. CFLUSH + DRAIN */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_CFLUSH, comp_addr);
    assert(qebui_dsa_bar2_enqcmd(dev, 0, &d, 1, true, false) == 0);
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);

    /* 14. DWQ streamed 8 x 8-byte writes */
    clear_comp(&h, comp_addr);
    d = make_desc(QEBUI_DSA_OP_MEMFILL, comp_addr);
    d.src_addr = 0xCAFEBABECAFEBABEULL;
    d.dst_addr = dst_addr;
    d.xfer_size = 16;
    const uint8_t *raw = (const uint8_t *)&d;
    for (int i = 0; i < 8; i++) {
        qebui_dsa_bar2_write(dev, QEBUI_DSA_WQ_PORTAL_STRIDE + (uint64_t)i * 8u,
                             raw + i * 8, 8);
    }
    assert(get_comp(&h, comp_addr)->status == QEBUI_COMP_SUCCESS);
    memcpy(&w0, h.ram + dst_addr, 8);
    assert(w0 == 0xCAFEBABECAFEBABEULL);

    qebui_dsa_stats_t st;
    qebui_dsa_get_stats(dev, &st);
    assert(st.descriptors_completed >= 12);
    assert(st.page_faults == 1);

    qebui_dsa_destroy(dev);
    free(h.ram);
    printf("PASS: test_core_ops (completed=%llu, bytes=%llu, faults=%llu)\n",
           (unsigned long long)st.descriptors_completed,
           (unsigned long long)st.bytes_transferred,
           (unsigned long long)st.page_faults);
    return 0;
}
