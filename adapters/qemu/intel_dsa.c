/*
 * Qebui - QEMU PCIe Device Adapter for Intel Data Streaming Accelerator (DSA)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pcie.h"
#include "hw/pci/msix.h"
#include "hw/core/qdev-properties.h"
#include "hw/i386/intel_iommu.h"
#include "hw/misc/intel_dsa_portal.h"
#include "qom/object.h"

#include "qebui/dsa_device.h"

#define TYPE_INTEL_DSA "intel-dsa"
OBJECT_DECLARE_SIMPLE_TYPE(IntelDSAState, INTEL_DSA)

/* PCIe Extended Capability offsets */
#define INTEL_DSA_ATS_OFFSET   0x100
#define INTEL_DSA_PRI_OFFSET   0x120
#define INTEL_DSA_PASID_OFFSET 0x140

struct IntelDSAState {
    PCIDevice parent_obj;

    MemoryRegion bar0;
    MemoryRegion bar2;

    qebui_dsa_device_t *dsa;

    /* QOM properties */
    uint32_t version;
    uint32_t wqs;
    uint32_t groups;
    uint32_t engines;
};

/* ---------------- Host callbacks for libqebui_dsa ---------------- */

static int qemu_dsa_dma_read(void *opaque, uint32_t pasid, bool pasid_en,
                             bool priv, uint64_t addr, void *buf, size_t len)
{
    IntelDSAState *s = opaque;
    PCIDevice *pdev = PCI_DEVICE(s);
    (void)priv;

    if (pasid_en) {
        return vtd_pasid_dma_rw(pdev, pasid, addr, buf, len, false);
    }
    return pci_dma_read(pdev, addr, buf, len) == MEMTX_OK ? 0 : -EFAULT;
}

static int qemu_dsa_dma_write(void *opaque, uint32_t pasid, bool pasid_en,
                              bool priv, uint64_t addr, const void *buf,
                              size_t len)
{
    IntelDSAState *s = opaque;
    PCIDevice *pdev = PCI_DEVICE(s);
    (void)priv;

    if (pasid_en) {
        return vtd_pasid_dma_rw(pdev, pasid, addr, (void *)buf, len, true);
    }
    return pci_dma_write(pdev, addr, buf, len) == MEMTX_OK ? 0 : -EFAULT;
}

static void qemu_dsa_trigger_msix(void *opaque, uint16_t vector)
{
    IntelDSAState *s = opaque;
    PCIDevice *pdev = PCI_DEVICE(s);

    if (msix_enabled(pdev) && vector < QEBUI_DSA_MSIX_VECTORS) {
        msix_notify(pdev, vector);
    }
}

static void qemu_dsa_log(void *opaque, int level, const char *fmt, ...)
{
    (void)opaque;
    if (level > QEBUI_LOG_WARN) {
        return;
    }
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    qemu_log("[intel-dsa] %s\n", msg);
}

/* ---------------- ENQCMD / MOVDIR64B portal dispatch ---------------- */

static bool qemu_dsa_portal_match(void *opaque, hwaddr gpa)
{
    IntelDSAState *s = opaque;
    PCIDevice *pdev = PCI_DEVICE(s);
    pcibus_t bar2_addr = pci_get_bar_addr(pdev, QEBUI_DSA_WQ_BAR);
    if (bar2_addr == PCI_BAR_UNMAPPED) {
        return false;
    }
    uint64_t bar2_size = qebui_dsa_get_bar2_size(s->dsa);
    return (gpa >= bar2_addr) && (gpa < bar2_addr + bar2_size);
}

static int qemu_dsa_portal_submit(void *opaque, hwaddr gpa, const void *desc64,
                                  uint32_t pasid, bool pasid_valid,
                                  bool is_supervisor, bool is_enqcmd)
{
    IntelDSAState *s = opaque;
    PCIDevice *pdev = PCI_DEVICE(s);
    pcibus_t bar2_addr = pci_get_bar_addr(pdev, QEBUI_DSA_WQ_BAR);
    if (bar2_addr == PCI_BAR_UNMAPPED) {
        return 1;
    }
    uint64_t offset = (uint64_t)(gpa - bar2_addr);

    if (is_enqcmd) {
        return qebui_dsa_bar2_enqcmd(s->dsa, offset, desc64,
                                     pasid, pasid_valid, is_supervisor);
    }
    qebui_dsa_bar2_write(s->dsa, offset, desc64, 64);
    return 0;
}

static const QebuiPortalOps qemu_dsa_portal_ops = {
    .match  = qemu_dsa_portal_match,
    .submit = qemu_dsa_portal_submit,
};

/* ---------------- BAR0 / BAR2 MMIO handlers ---------------- */

static uint64_t intel_dsa_bar0_read(void *opaque, hwaddr addr, unsigned size)
{
    IntelDSAState *s = opaque;
    return qebui_dsa_bar0_read(s->dsa, (uint64_t)addr, size);
}

static void intel_dsa_bar0_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    IntelDSAState *s = opaque;
    qebui_dsa_bar0_write(s->dsa, (uint64_t)addr, val, size);
}

static const MemoryRegionOps intel_dsa_bar0_ops = {
    .read = intel_dsa_bar0_read,
    .write = intel_dsa_bar0_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
};

static uint64_t intel_dsa_bar2_read(void *opaque, hwaddr addr, unsigned size)
{
    (void)opaque; (void)addr; (void)size;
    return 0;
}

static void intel_dsa_bar2_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    IntelDSAState *s = opaque;
    qebui_dsa_bar2_write(s->dsa, (uint64_t)addr, &val, size);
}

static const MemoryRegionOps intel_dsa_bar2_ops = {
    .read = intel_dsa_bar2_read,
    .write = intel_dsa_bar2_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
};

/* ---------------- PCIe lifecycle ---------------- */

static void intel_dsa_add_ext_caps(PCIDevice *pdev)
{
    /* ATS extended capability (required for SVA/PASID) */
    pcie_ats_init(pdev, INTEL_DSA_ATS_OFFSET, true);

    /* PRI extended capability (Page Request Interface, required for IOPF/SVA) */
    pcie_add_capability(pdev, PCI_EXT_CAP_ID_PRI, 1,
                        INTEL_DSA_PRI_OFFSET, PCI_EXT_CAP_PRI_SIZEOF);
    /* PR Status: Stopped=1 (0x100) | PRG Response PASID Required (0x8000) */
    pci_set_word(pdev->config + INTEL_DSA_PRI_OFFSET + PCI_PRI_STATUS,
                 PCI_PRI_STATUS_STOPPED | PCI_PRI_STATUS_PASID);
    pci_set_long(pdev->config + INTEL_DSA_PRI_OFFSET + PCI_PRI_MAX_REQ, 32);
    pci_set_word(pdev->wmask + INTEL_DSA_PRI_OFFSET + PCI_PRI_CTRL,
                 PCI_PRI_CTRL_ENABLE | PCI_PRI_CTRL_RESET);
    pci_set_long(pdev->wmask + INTEL_DSA_PRI_OFFSET + PCI_PRI_ALLOC_REQ,
                 0xffffffffu);

    /* PASID extended capability (20-bit width, Exec + Priv supported) */
    pcie_add_capability(pdev, PCI_EXT_CAP_ID_PASID, 1,
                        INTEL_DSA_PASID_OFFSET, PCI_EXT_CAP_PASID_SIZEOF);
    /* Cap: Exec (bit 1) | Priv (bit 2) | Max PASID Width = 20 (bits 12:8 = 0x14) */
    pci_set_word(pdev->config + INTEL_DSA_PASID_OFFSET + PCI_PASID_CAP,
                 PCI_PASID_CAP_EXEC | PCI_PASID_CAP_PRIV | (0x14u << 8));
    pci_set_word(pdev->wmask + INTEL_DSA_PASID_OFFSET + PCI_PASID_CTRL,
                 PCI_PASID_CTRL_ENABLE | PCI_PASID_CTRL_EXEC | PCI_PASID_CTRL_PRIV);
}

static void intel_dsa_realize(PCIDevice *pdev, Error **errp)
{
    IntelDSAState *s = INTEL_DSA(pdev);

    qebui_dsa_config_t cfg;
    qebui_dsa_default_config(&cfg);
    cfg.version = (s->version == 1) ? QEBUI_DSA_VER_1_0 : QEBUI_DSA_VER_2_0;
    cfg.num_wqs = s->wqs;
    cfg.num_groups = s->groups;
    cfg.num_engines = s->engines;

    qebui_dsa_host_ops_t ops = {
        .dma_read     = qemu_dsa_dma_read,
        .dma_write    = qemu_dsa_dma_write,
        .trigger_msix = qemu_dsa_trigger_msix,
        .log          = qemu_dsa_log,
    };

    s->dsa = qebui_dsa_create(&cfg, &ops, s);
    if (!s->dsa) {
        error_setg(errp, "Failed to allocate Qebui Intel DSA core state");
        return;
    }

    pci_config_set_vendor_id(pdev->config, QEBUI_DSA_VENDOR_ID);
    pci_config_set_device_id(pdev->config, QEBUI_DSA_DEVICE_ID);
    pci_config_set_revision(pdev->config,
                            (cfg.version >= QEBUI_DSA_VER_2_0) ?
                            QEBUI_DSA_REVISION_V2 : QEBUI_DSA_REVISION_V1);
    pci_config_set_class(pdev->config, PCI_CLASS_SYSTEM_OTHER);
    pci_set_word(pdev->config + PCI_SUBSYSTEM_VENDOR_ID, QEBUI_DSA_SUBSYS_VENDOR_ID);
    pci_set_word(pdev->config + PCI_SUBSYSTEM_ID, QEBUI_DSA_SUBSYS_DEVICE_ID);

    /* PCIe Endpoint capability (RCiEP when attached to pcie.0) */
    int rc = pcie_endpoint_cap_init(pdev, 0x40);
    if (rc < 0) {
        error_setg_errno(errp, -rc, "Failed to initialize PCIe capability");
        qebui_dsa_destroy(s->dsa);
        s->dsa = NULL;
        return;
    }

    /* BAR0: 16 KiB MMIO registers + MSI-X table/PBA */
    memory_region_init_io(&s->bar0, OBJECT(s), &intel_dsa_bar0_ops, s,
                          "intel-dsa-bar0", QEBUI_DSA_BAR0_SIZE);
    pci_register_bar(pdev, QEBUI_DSA_MMIO_BAR,
                     PCI_BASE_ADDRESS_SPACE_MEMORY | PCI_BASE_ADDRESS_MEM_TYPE_64,
                     &s->bar0);

    /* BAR2: Work Queue submission portals (4 pages per WQ) */
    uint32_t bar2_size = qebui_dsa_get_bar2_size(s->dsa);
    memory_region_init_io(&s->bar2, OBJECT(s), &intel_dsa_bar2_ops, s,
                          "intel-dsa-bar2", bar2_size);
    pci_register_bar(pdev, QEBUI_DSA_WQ_BAR,
                     PCI_BASE_ADDRESS_SPACE_MEMORY | PCI_BASE_ADDRESS_MEM_TYPE_64 |
                     PCI_BASE_ADDRESS_MEM_PREFETCH,
                     &s->bar2);

    /* MSI-X: 9 vectors (0 = misc/cmd, 1..8 = WQs) */
    rc = msix_init(pdev, QEBUI_DSA_MSIX_VECTORS,
                   &s->bar0, QEBUI_DSA_MMIO_BAR, QEBUI_MSIX_TABLE_OFFSET,
                   &s->bar0, QEBUI_DSA_MMIO_BAR, QEBUI_MSIX_PBA_OFFSET,
                   0x80, errp);
    if (rc < 0) {
        qebui_dsa_destroy(s->dsa);
        s->dsa = NULL;
        return;
    }
    for (uint32_t i = 0; i < QEBUI_DSA_MSIX_VECTORS; i++) {
        msix_vector_use(pdev, i);
    }

    /* Extended capabilities for Linux idxd SVA/PASID */
    intel_dsa_add_ext_caps(pdev);

    /* Register with ENQCMD/MOVDIR64B portal dispatcher */
    qebui_portal_register(&qemu_dsa_portal_ops, s);
}

static void intel_dsa_exit(PCIDevice *pdev)
{
    IntelDSAState *s = INTEL_DSA(pdev);
    qebui_portal_unregister(s);
    msix_unuse_all_vectors(pdev);
    msix_uninit(pdev, &s->bar0, &s->bar0);
    qebui_dsa_destroy(s->dsa);
    s->dsa = NULL;
}

static void intel_dsa_reset(DeviceState *dev)
{
    IntelDSAState *s = INTEL_DSA(dev);
    if (s->dsa) {
        qebui_dsa_reset(s->dsa);
    }
}

static const Property intel_dsa_properties[] = {
    DEFINE_PROP_UINT32("version", IntelDSAState, version, 2),
    DEFINE_PROP_UINT32("wqs",     IntelDSAState, wqs,     8),
    DEFINE_PROP_UINT32("groups",  IntelDSAState, groups,  4),
    DEFINE_PROP_UINT32("engines", IntelDSAState, engines, 4),
};

static void intel_dsa_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    (void)data;
    k->realize = intel_dsa_realize;
    k->exit = intel_dsa_exit;
    k->vendor_id = QEBUI_DSA_VENDOR_ID;
    k->device_id = QEBUI_DSA_DEVICE_ID;
    k->class_id = PCI_CLASS_SYSTEM_OTHER;
    device_class_set_legacy_reset(dc, intel_dsa_reset);
    device_class_set_props(dc, intel_dsa_properties);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    dc->desc = "Intel Data Streaming Accelerator (DSA 1.0/2.0) via Qebui";
}

static const TypeInfo intel_dsa_info = {
    .name = TYPE_INTEL_DSA,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(IntelDSAState),
    .class_init = intel_dsa_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_PCIE_DEVICE },
        { },
    },
};

static void intel_dsa_register_types(void)
{
    type_register_static(&intel_dsa_info);
}

type_init(intel_dsa_register_types)
