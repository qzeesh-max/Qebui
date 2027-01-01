/*
 * Qebui - VirtualBox PDM PCIe Device Plugin Adapter for Intel DSA
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Build against VirtualBox SDK/PDM headers, or with
 * -DQEBUI_VBOX_STANDALONE_CHECK for compile verification.
 */
#include "qebui/dsa_device.h"

#include <errno.h>
#include <string.h>

#ifdef QEBUI_VBOX_STANDALONE_CHECK
/* Minimal stub types mirroring VirtualBox PDM device API */
typedef struct PDMDEVINS {
    void    *pvInstanceData;
    uint8_t *pMockRam;
    size_t   cbMockRam;
    uint32_t cMsixRaised;
    uint16_t uLastMsixVec;
} PDMDEVINS;
typedef PDMDEVINS *PPDMDEVINS;
typedef uint64_t RTGCPHYS;
typedef int (*PFNPDMMMIOREAD)(PPDMDEVINS, void *, RTGCPHYS, void *, unsigned);
typedef int (*PFNPDMMMIOWRITE)(PPDMDEVINS, void *, RTGCPHYS, void const *, unsigned);
#define VINF_SUCCESS 0
#define VERR_NO_MEMORY (-8)
#define PDMDEVINS_2_DATA(pDevIns, type) ((type)((pDevIns)->pvInstanceData))
#else
#include <VBox/vmm/pdmdev.h>
#include <VBox/vmm/mm.h>
#include <VBox/pci.h>
#include <iprt/err.h>
#endif

typedef struct QebuiVBoxDSA {
    PPDMDEVINS          pDevIns;
    qebui_dsa_device_t *dsa;
} QebuiVBoxDSA;

static int vbox_dma_read(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                         uint64_t addr, void *buf, size_t len)
{
    (void)pasid; (void)priv;
    if (pasid_en) {
        return -EFAULT;
    }
    QebuiVBoxDSA *self = (QebuiVBoxDSA *)opaque;
#ifdef QEBUI_VBOX_STANDALONE_CHECK
    if (!self->pDevIns->pMockRam ||
        addr >= self->pDevIns->cbMockRam ||
        len > self->pDevIns->cbMockRam - addr) {
        return -EFAULT;
    }
    memcpy(buf, self->pDevIns->pMockRam + addr, len);
    return 0;
#else
    return PDMDevHlpPhysRead(self->pDevIns, (RTGCPHYS)addr, buf, len) == VINF_SUCCESS
           ? 0 : -EFAULT;
#endif
}

static int vbox_dma_write(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                          uint64_t addr, const void *buf, size_t len)
{
    (void)pasid; (void)priv;
    if (pasid_en) {
        return -EFAULT;
    }
    QebuiVBoxDSA *self = (QebuiVBoxDSA *)opaque;
#ifdef QEBUI_VBOX_STANDALONE_CHECK
    if (!self->pDevIns->pMockRam ||
        addr >= self->pDevIns->cbMockRam ||
        len > self->pDevIns->cbMockRam - addr) {
        return -EFAULT;
    }
    memcpy(self->pDevIns->pMockRam + addr, buf, len);
    return 0;
#else
    return PDMDevHlpPhysWrite(self->pDevIns, (RTGCPHYS)addr, buf, len) == VINF_SUCCESS
           ? 0 : -EFAULT;
#endif
}

static void vbox_trigger_msix(void *opaque, uint16_t vector)
{
    QebuiVBoxDSA *self = (QebuiVBoxDSA *)opaque;
#ifdef QEBUI_VBOX_STANDALONE_CHECK
    self->pDevIns->cMsixRaised++;
    self->pDevIns->uLastMsixVec = vector;
#else
    PDMDevHlpPCISetIrq(self->pDevIns, (int)vector, 1);
#endif
}

int qebui_vbox_bar0_read(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                         void *pv, unsigned cb)
{
    (void)pvUser;
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    uint64_t val = qebui_dsa_bar0_read(self->dsa, (uint64_t)off, cb);
    memcpy(pv, &val, cb);
    return VINF_SUCCESS;
}

int qebui_vbox_bar0_write(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                          void const *pv, unsigned cb)
{
    (void)pvUser;
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    uint64_t val = 0;
    memcpy(&val, pv, cb);
    qebui_dsa_bar0_write(self->dsa, (uint64_t)off, val, cb);
    return VINF_SUCCESS;
}

int qebui_vbox_bar2_write(PPDMDEVINS pDevIns, void *pvUser, RTGCPHYS off,
                          void const *pv, unsigned cb)
{
    (void)pvUser;
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    qebui_dsa_bar2_write(self->dsa, (uint64_t)off, pv, cb);
    return VINF_SUCCESS;
}

int qebui_vbox_dsa_construct(PPDMDEVINS pDevIns)
{
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    self->pDevIns = pDevIns;
    qebui_dsa_config_t cfg;
    qebui_dsa_default_config(&cfg);
    qebui_dsa_host_ops_t ops = {
        .dma_read     = vbox_dma_read,
        .dma_write    = vbox_dma_write,
        .trigger_msix = vbox_trigger_msix,
        .log          = NULL,
    };
    self->dsa = qebui_dsa_create(&cfg, &ops, self);
    return self->dsa ? VINF_SUCCESS : VERR_NO_MEMORY;
}

void qebui_vbox_dsa_destruct(PPDMDEVINS pDevIns)
{
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    qebui_dsa_destroy(self->dsa);
    self->dsa = NULL;
}

void qebui_vbox_dsa_reset(PPDMDEVINS pDevIns)
{
    QebuiVBoxDSA *self = PDMDEVINS_2_DATA(pDevIns, QebuiVBoxDSA *);
    if (self->dsa) {
        qebui_dsa_reset(self->dsa);
    }
}

#ifdef QEBUI_VBOX_STANDALONE_CHECK
size_t qebui_vbox_dsa_instance_size(void)
{
    return sizeof(QebuiVBoxDSA);
}
#endif
