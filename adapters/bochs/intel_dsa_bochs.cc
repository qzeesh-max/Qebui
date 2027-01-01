/*
 * Qebui - Bochs PCI Device Plugin Adapter for Intel DSA
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Build in-tree inside Bochs iodev/ or standalone with
 * -DQEBUI_BOCHS_STANDALONE_CHECK for compile verification.
 */
#include "qebui/dsa_device.h"

#include <cstdint>
#include <cstring>
#include <errno.h>

#ifdef QEBUI_BOCHS_STANDALONE_CHECK
/* Minimal stub types mirroring Bochs PCI device plugin API */
using Bit8u  = uint8_t;
using Bit16u = uint16_t;
using Bit32u = uint32_t;
using Bit64u = uint64_t;
using bx_phy_address = uint64_t;

class bx_pci_device_c {
public:
    virtual ~bx_pci_device_c() = default;
    virtual void init() {}
    virtual void reset(unsigned type) { (void)type; }
    virtual void pci_write_handler(Bit8u address, Bit32u value, unsigned io_len) {
        (void)address; (void)value; (void)io_len;
    }
protected:
    Bit8u pci_conf[256] = {};
    void init_pci_conf(Bit16u vendor, Bit16u device, Bit8u rev,
                       Bit32u classcode, Bit8u headtype, Bit8u intpin) {
        std::memcpy(pci_conf + 0x00, &vendor, 2);
        std::memcpy(pci_conf + 0x02, &device, 2);
        pci_conf[0x08] = rev;
        pci_conf[0x09] = static_cast<Bit8u>(classcode & 0xFFu);
        pci_conf[0x0A] = static_cast<Bit8u>((classcode >> 8) & 0xFFu);
        pci_conf[0x0B] = static_cast<Bit8u>((classcode >> 16) & 0xFFu);
        pci_conf[0x0E] = headtype;
        pci_conf[0x3D] = intpin;
    }
    void dma_read_physical(bx_phy_address addr, unsigned len, void *buf) {
        if (mock_ram_ && addr < mock_ram_size_ && len <= mock_ram_size_ - addr) {
            std::memcpy(buf, mock_ram_ + addr, len);
        } else {
            std::memset(buf, 0, len);
        }
    }
    void dma_write_physical(bx_phy_address addr, unsigned len, const void *buf) {
        if (mock_ram_ && addr < mock_ram_size_ && len <= mock_ram_size_ - addr) {
            std::memcpy(mock_ram_ + addr, buf, len);
        }
    }
    void record_msix(uint16_t vec) {
        msix_count_++;
        last_msix_vec_ = vec;
    }
public:
    void set_mock_ram(uint8_t *ram, size_t sz) {
        mock_ram_ = ram;
        mock_ram_size_ = sz;
    }
    Bit8u pci_conf_u8(Bit8u off) const {
        return pci_conf[off];
    }
    Bit16u pci_conf_u16(Bit8u off) const {
        Bit16u v = 0;
        std::memcpy(&v, pci_conf + off, sizeof(v));
        return v;
    }
    uint32_t msix_count() const { return msix_count_; }
    uint16_t last_msix_vec() const { return last_msix_vec_; }
private:
    uint8_t *mock_ram_ = nullptr;
    size_t mock_ram_size_ = 0;
    uint32_t msix_count_ = 0;
    uint16_t last_msix_vec_ = 0;
};
#else
#include "iodev.h"
#include "pci.h"
#endif

class bx_intel_dsa_c : public bx_pci_device_c {
public:
    bx_intel_dsa_c() {
        qebui_dsa_config_t cfg;
        qebui_dsa_default_config(&cfg);
        qebui_dsa_host_ops_t ops = {};
        ops.dma_read     = &bx_intel_dsa_c::s_dma_read;
        ops.dma_write    = &bx_intel_dsa_c::s_dma_write;
        ops.trigger_msix = &bx_intel_dsa_c::s_trigger_msix;
        dsa_ = qebui_dsa_create(&cfg, &ops, this);
    }

    ~bx_intel_dsa_c() override {
        qebui_dsa_destroy(dsa_);
    }

    void init() override {
        init_pci_conf(QEBUI_DSA_VENDOR_ID, QEBUI_DSA_DEVICE_ID,
                      QEBUI_DSA_REVISION_V2, QEBUI_DSA_CLASS_CODE,
                      0x00, 0x00);
    }

    void reset(unsigned type) override {
        (void)type;
        if (dsa_) {
            qebui_dsa_reset(dsa_);
        }
    }

    Bit32u mmio_bar0_read(Bit64u offset, unsigned len) {
        if (!dsa_) return 0;
        return static_cast<Bit32u>(qebui_dsa_bar0_read(dsa_, offset, len));
    }

    void mmio_bar0_write(Bit64u offset, Bit32u value, unsigned len) {
        if (dsa_) {
            qebui_dsa_bar0_write(dsa_, offset, value, len);
        }
    }

    void portal_bar2_write(Bit64u offset, const void *data, unsigned len) {
        if (dsa_) {
            qebui_dsa_bar2_write(dsa_, offset, data, len);
        }
    }

    int portal_bar2_enqcmd(Bit64u offset, const void *desc64,
                           Bit32u pasid, bool pasid_valid, bool priv) {
        if (!dsa_) return 1;
        return qebui_dsa_bar2_enqcmd(dsa_, offset, desc64, pasid, pasid_valid, priv);
    }

private:
    static int s_dma_read(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                          uint64_t addr, void *buf, size_t len) {
        (void)pasid; (void)priv;
        if (pasid_en) {
            /* Bochs lacks VT-d Scalable Mode PASID translation */
            return -EFAULT;
        }
        auto *self = static_cast<bx_intel_dsa_c *>(opaque);
        self->dma_read_physical(addr, static_cast<unsigned>(len), buf);
        return 0;
    }

    static int s_dma_write(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                           uint64_t addr, const void *buf, size_t len) {
        (void)pasid; (void)priv;
        if (pasid_en) {
            return -EFAULT;
        }
        auto *self = static_cast<bx_intel_dsa_c *>(opaque);
        self->dma_write_physical(addr, static_cast<unsigned>(len), buf);
        return 0;
    }

    static void s_trigger_msix(void *opaque, uint16_t vector) {
#ifdef QEBUI_BOCHS_STANDALONE_CHECK
        static_cast<bx_intel_dsa_c *>(opaque)->record_msix(vector);
#else
        (void)opaque; (void)vector;
#endif
    }

    qebui_dsa_device_t *dsa_ = nullptr;
};

#ifdef QEBUI_BOCHS_STANDALONE_CHECK
extern "C" {

void *qebui_bochs_test_create(uint8_t *ram, size_t ram_size) {
    auto *dev = new bx_intel_dsa_c();
    dev->set_mock_ram(ram, ram_size);
    return dev;
}

void qebui_bochs_test_destroy(void *obj) {
    delete static_cast<bx_intel_dsa_c *>(obj);
}

void qebui_bochs_test_init(void *obj) {
    static_cast<bx_intel_dsa_c *>(obj)->init();
}

void qebui_bochs_test_reset(void *obj) {
    static_cast<bx_intel_dsa_c *>(obj)->reset(0);
}

uint8_t qebui_bochs_test_pci_conf_u8(void *obj, uint8_t off) {
    return static_cast<bx_intel_dsa_c *>(obj)->pci_conf_u8(off);
}

uint16_t qebui_bochs_test_pci_conf_u16(void *obj, uint8_t off) {
    return static_cast<bx_intel_dsa_c *>(obj)->pci_conf_u16(off);
}

uint32_t qebui_bochs_test_bar0_read(void *obj, uint64_t off, unsigned len) {
    return static_cast<bx_intel_dsa_c *>(obj)->mmio_bar0_read(off, len);
}

void qebui_bochs_test_bar0_write(void *obj, uint64_t off, uint32_t val, unsigned len) {
    static_cast<bx_intel_dsa_c *>(obj)->mmio_bar0_write(off, val, len);
}

void qebui_bochs_test_bar2_write(void *obj, uint64_t off, const void *data, unsigned len) {
    static_cast<bx_intel_dsa_c *>(obj)->portal_bar2_write(off, data, len);
}

int qebui_bochs_test_bar2_enqcmd(void *obj, uint64_t off, const void *desc64,
                                 uint32_t pasid, bool pasid_valid, bool priv) {
    return static_cast<bx_intel_dsa_c *>(obj)->portal_bar2_enqcmd(
        off, desc64, pasid, pasid_valid, priv);
}

uint32_t qebui_bochs_test_msix_count(void *obj) {
    return static_cast<bx_intel_dsa_c *>(obj)->msix_count();
}

uint16_t qebui_bochs_test_last_msix_vec(void *obj) {
    return static_cast<bx_intel_dsa_c *>(obj)->last_msix_vec();
}

} /* extern "C" */
#else
static bx_intel_dsa_c *theIntelDSA = nullptr;
PLUGIN_ENTRY_FOR_MODULE(intel_dsa)
{
    if (mode == PLUGIN_INIT) {
        theIntelDSA = new bx_intel_dsa_c();
        DEV_register_pci_handlers(theIntelDSA, nullptr, "intel_dsa", "Intel DSA");
    } else if (mode == PLUGIN_FINI) {
        delete theIntelDSA;
        theIntelDSA = nullptr;
    }
    return 0;
}
#endif
