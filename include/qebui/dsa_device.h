/*
 * Qebui - Intel DSA Emulation Core Device API
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef QEBUI_DSA_DEVICE_H
#define QEBUI_DSA_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "qebui/dsa_spec.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Log severity levels */
enum qebui_log_level {
    QEBUI_LOG_ERROR = 0,
    QEBUI_LOG_WARN  = 1,
    QEBUI_LOG_INFO  = 2,
    QEBUI_LOG_DEBUG = 3,
};

/* Host emulator callbacks */
typedef struct qebui_dsa_host_ops {
    /*
     * Read/write guest memory. If pasid_en is true, addr is a guest virtual
     * address in the address space identified by pasid (20-bit). Otherwise
     * addr is a guest physical / IOVA address.
     *
     * Return 0 on success, -EFAULT on translation/page fault, or another
     * negative errno on fatal error.
     */
    int (*dma_read)(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                    uint64_t addr, void *buf, size_t len);
    int (*dma_write)(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                     uint64_t addr, const void *buf, size_t len);

    /* Raise an MSI-X interrupt vector (0 = misc/cmd, 1..num_wqs = WQ). */
    void (*trigger_msix)(void *opaque, uint16_t vector);

    /* Optional logging callback. */
    void (*log)(void *opaque, int level, const char *fmt, ...);
} qebui_dsa_host_ops_t;

/* Device configuration parameters */
typedef struct qebui_dsa_config {
    uint32_t version;           /* QEBUI_DSA_VER_1_0 or QEBUI_DSA_VER_2_0 (default) */
    uint32_t num_wqs;           /* 1..8 (default 8) */
    uint32_t num_groups;        /* 1..4 (default 4) */
    uint32_t num_engines;       /* 1..8 (default 4) */
    uint32_t total_wq_size;     /* default 128 */
    uint32_t max_xfer_shift;    /* default 30 (1 GiB) */
    uint32_t max_batch_shift;   /* default 10 (1024) */
    bool     strict_opcfg;      /* enforce WQCFG op_config on DSA 2.0 */
} qebui_dsa_config_t;

/* Runtime telemetry */
typedef struct qebui_dsa_stats {
    uint64_t descriptors_submitted;
    uint64_t descriptors_completed;
    uint64_t descriptors_failed;
    uint64_t enqcmd_accepted;
    uint64_t enqcmd_retried;
    uint64_t dwq_submitted;
    uint64_t bytes_transferred;
    uint64_t page_faults;
    uint64_t msix_raised;
    uint64_t commands_executed;
} qebui_dsa_stats_t;

/* Opaque device handle */
typedef struct qebui_dsa_device qebui_dsa_device_t;

/* Populate config with recommended Intel DSA 2.0 defaults */
void qebui_dsa_default_config(qebui_dsa_config_t *cfg);

/* Lifecycle */
qebui_dsa_device_t *qebui_dsa_create(const qebui_dsa_config_t *cfg,
                                     const qebui_dsa_host_ops_t *ops,
                                     void *opaque);
void qebui_dsa_destroy(qebui_dsa_device_t *dev);
void qebui_dsa_reset(qebui_dsa_device_t *dev);

/* PCI config space helpers (reads return 0 for unimplemented offsets) */
uint32_t qebui_dsa_get_bar2_size(const qebui_dsa_device_t *dev);
uint32_t qebui_dsa_get_version(const qebui_dsa_device_t *dev);
uint32_t qebui_dsa_get_device_state(const qebui_dsa_device_t *dev);
uint32_t qebui_dsa_get_wq_state(const qebui_dsa_device_t *dev, uint32_t wq_idx);
uint32_t qebui_dsa_get_wq_mode(const qebui_dsa_device_t *dev, uint32_t wq_idx);

/* BAR0 MMIO access (size: 1, 2, 4, or 8 bytes) */
uint64_t qebui_dsa_bar0_read(qebui_dsa_device_t *dev, uint64_t offset, unsigned size);
void     qebui_dsa_bar0_write(qebui_dsa_device_t *dev, uint64_t offset,
                              uint64_t value, unsigned size);

/*
 * BAR2 portal access:
 * - qebui_dsa_bar2_write: handles DWQ MOVDIR64B / byte-streamed 64B writes.
 * - qebui_dsa_bar2_enqcmd: handles atomic 64B SWQ ENQCMD/ENQCMDS submission.
 *   Returns 0 if accepted (x86 ZF=0), 1 if rejected/retry (x86 ZF=1).
 *   pasid_override_valid: if true, overrides desc dword 0 PASID & priv
 *   (used by ENQCMD from CPU MSR IA32_PASID).
 */
void qebui_dsa_bar2_write(qebui_dsa_device_t *dev, uint64_t offset,
                          const void *data, size_t len);
int  qebui_dsa_bar2_enqcmd(qebui_dsa_device_t *dev, uint64_t offset,
                           const void *desc64, uint32_t pasid_override,
                           bool pasid_override_valid, bool is_supervisor);

/* Direct descriptor submission (useful for unit tests & SW harnesses) */
int qebui_dsa_submit_raw(qebui_dsa_device_t *dev, uint32_t wq_idx,
                         const qebui_dsa_hw_desc_t *desc,
                         bool pasid_en, bool is_priv);

/* Telemetry */
void qebui_dsa_get_stats(const qebui_dsa_device_t *dev, qebui_dsa_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* QEBUI_DSA_DEVICE_H */
