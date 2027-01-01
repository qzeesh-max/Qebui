/*
 * Qebui - Behavioral Host Test for Bochs PCI Device Plugin Adapter
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_spec.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
void    *qebui_bochs_test_create(uint8_t *ram, size_t ram_size);
void     qebui_bochs_test_destroy(void *obj);
void     qebui_bochs_test_init(void *obj);
void     qebui_bochs_test_reset(void *obj);
uint8_t  qebui_bochs_test_pci_conf_u8(void *obj, uint8_t off);
uint16_t qebui_bochs_test_pci_conf_u16(void *obj, uint8_t off);
uint32_t qebui_bochs_test_bar0_read(void *obj, uint64_t off, unsigned len);
void     qebui_bochs_test_bar0_write(void *obj, uint64_t off, uint32_t val, unsigned len);
void     qebui_bochs_test_bar2_write(void *obj, uint64_t off, const void *data, unsigned len);
int      qebui_bochs_test_bar2_enqcmd(void *obj, uint64_t off, const void *desc64,
                                      uint32_t pasid, bool pasid_valid, bool priv);
uint32_t qebui_bochs_test_msix_count(void *obj);
uint16_t qebui_bochs_test_last_msix_vec(void *obj);
}

static constexpr size_t kRamSize = 1024u * 1024u;

static qebui_dsa_hw_desc_t make_desc(uint8_t opcode, uint64_t comp_addr) {
    qebui_dsa_hw_desc_t d;
    std::memset(&d, 0, sizeof(d));
    d.flags_opcode = (static_cast<uint32_t>(opcode) << 24) |
                     QEBUI_OP_FLAG_CRAV | QEBUI_OP_FLAG_RCR;
    d.completion_addr = comp_addr;
    return d;
}

static const qebui_dsa_comp_rec_t *get_comp(const uint8_t *ram, uint64_t addr) {
    return reinterpret_cast<const qebui_dsa_comp_rec_t *>(ram + addr);
}

int main() {
    auto *ram = static_cast<uint8_t *>(std::calloc(1, kRamSize));
    assert(ram != nullptr);

    void *dev = qebui_bochs_test_create(ram, kRamSize);
    assert(dev != nullptr);
    qebui_bochs_test_init(dev);

    /* Verify PCI config space populated by init() */
    assert(qebui_bochs_test_pci_conf_u16(dev, 0x00) == QEBUI_DSA_VENDOR_ID);
    assert(qebui_bochs_test_pci_conf_u16(dev, 0x02) == QEBUI_DSA_DEVICE_ID);
    assert(qebui_bochs_test_pci_conf_u8(dev, 0x08) == QEBUI_DSA_REVISION_V2);
    uint32_t class_code = static_cast<uint32_t>(qebui_bochs_test_pci_conf_u8(dev, 0x09)) |
                          (static_cast<uint32_t>(qebui_bochs_test_pci_conf_u8(dev, 0x0A)) << 8) |
                          (static_cast<uint32_t>(qebui_bochs_test_pci_conf_u8(dev, 0x0B)) << 16);
    assert(class_code == QEBUI_DSA_CLASS_CODE);

    /* Verify BAR0 VERSION & OPCAP */
    assert(qebui_bochs_test_bar0_read(dev, QEBUI_REG_VER, 4) == QEBUI_DSA_VER_2_0);
    uint32_t opcap_lo = qebui_bochs_test_bar0_read(dev, QEBUI_REG_OPCAP, 4);
    assert((opcap_lo & (1u << QEBUI_DSA_OP_MEMMOVE)) != 0);

    /* Enable device, WQ0 (shared), and WQ1 (dedicated) */
    qebui_bochs_test_bar0_write(dev, QEBUI_REG_CMD, QEBUI_CMD_ENABLE_DEVICE << 20, 4);
    assert((qebui_bochs_test_bar0_read(dev, QEBUI_REG_GENSTS, 4) & 3u) == QEBUI_DEV_STATE_ENABLED);

    qebui_bochs_test_bar0_write(dev, QEBUI_WQCFG_OFFSET + 0, 16, 4);
    qebui_bochs_test_bar0_write(dev, QEBUI_WQCFG_OFFSET + 8, QEBUI_WQ_MODE_SHARED, 4);
    qebui_bochs_test_bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 0u, 4);

    qebui_bochs_test_bar0_write(dev, QEBUI_WQCFG_OFFSET + 64 + 0, 16, 4);
    qebui_bochs_test_bar0_write(dev, QEBUI_WQCFG_OFFSET + 64 + 8, QEBUI_WQ_MODE_DEDICATED, 4);
    qebui_bochs_test_bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 1u, 4);

    const uint64_t comp_addr = 0x1000;
    const uint64_t src_addr  = 0x2000;
    const uint64_t dst_addr  = 0x8000;

    /* 1. Atomic 64B DWQ MEMMOVE on WQ1 */
    for (uint32_t i = 0; i < 4096; i++) {
        ram[src_addr + i] = static_cast<uint8_t>((i * 29u + 5u) & 0xFFu);
    }
    std::memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    qebui_dsa_hw_desc_t d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 4096;
    qebui_bochs_test_bar2_write(dev, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d));
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(std::memcmp(ram + src_addr, ram + dst_addr, 4096) == 0);

    /* 2. Streamed 8x8B DWQ MEMFILL on WQ1 */
    std::memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    std::memset(ram + dst_addr, 0, 64);
    d = make_desc(QEBUI_DSA_OP_MEMFILL, comp_addr);
    d.src_addr = 0x1122334455667788ULL;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    const auto *raw = reinterpret_cast<const uint8_t *>(&d);
    for (int i = 0; i < 8; i++) {
        qebui_bochs_test_bar2_write(
            dev, QEBUI_DSA_WQ_PORTAL_STRIDE + static_cast<uint64_t>(i * 8),
            raw + i * 8, 8);
    }
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    uint64_t w0 = 0;
    std::memcpy(&w0, ram + dst_addr, sizeof(w0));
    assert(w0 == 0x1122334455667788ULL);

    /* 3. COPY_CRC ("123456789" -> 0xE3069283) with RCI MSI-X */
    std::memcpy(ram + src_addr, "123456789", 9);
    std::memset(ram + dst_addr, 0, 16);
    std::memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    d = make_desc(QEBUI_DSA_OP_COPY_CRC, comp_addr);
    d.flags_opcode |= QEBUI_OP_FLAG_RCI;
    d.int_handle = 2;
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 9;
    qebui_bochs_test_bar2_write(dev, QEBUI_DSA_WQ_PORTAL_STRIDE, &d, sizeof(d));
    assert(get_comp(ram, comp_addr)->status == QEBUI_COMP_SUCCESS);
    assert(static_cast<uint32_t>(get_comp(ram, comp_addr)->op.crc_val) == 0xE3069283u);
    assert(std::memcmp(ram + dst_addr, "123456789", 9) == 0);
    assert(qebui_bochs_test_msix_count(dev) == 1);
    assert(qebui_bochs_test_last_msix_vec(dev) == 2);

    /* 4. PASID DMA must be rejected (-EFAULT) since Bochs lacks VT-d Scalable Mode */
    std::memset(ram + comp_addr, 0, sizeof(qebui_dsa_comp_rec_t));
    d = make_desc(QEBUI_DSA_OP_MEMMOVE, comp_addr);
    d.src_addr = src_addr;
    d.dst_addr = dst_addr;
    d.xfer_size = 64;
    assert(qebui_bochs_test_bar2_enqcmd(dev, 0, &d, 7, true, false) == 0);
    assert(get_comp(ram, comp_addr)->status != QEBUI_COMP_SUCCESS);
    assert((qebui_bochs_test_bar0_read(dev, QEBUI_REG_SWERR, 4) & QEBUI_SWERR_VALID) != 0);

    /* 5. Reset returns device to disabled state */
    qebui_bochs_test_reset(dev);
    assert((qebui_bochs_test_bar0_read(dev, QEBUI_REG_GENSTS, 4) & 3u) == QEBUI_DEV_STATE_DISABLED);

    qebui_bochs_test_destroy(dev);
    std::free(ram);
    std::printf("PASS: test_bochs_adapter\n");
    return 0;
}
