/*
 * Qebui - Internal DSA Device State & Helpers
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef QEBUI_DSA_INTERNAL_H
#define QEBUI_DSA_INTERNAL_H

#include "qebui/dsa_device.h"

/* Internal work queue config (64 bytes, exact HW register layout) */
typedef struct __attribute__((packed)) qebui_wqcfg_regs {
    uint16_t wq_size;
    uint16_t rsvd0;
    uint16_t wq_thresh;
    uint16_t rsvd1;
    uint32_t flags0;        /* mode[0], bof[1], ats_dis[2], prs_dis[3], prio[7:4], pasid[27:8], pasid_en[28], priv[29] */
    uint32_t flags1;        /* max_xfer_shift[4:0], max_batch_shift[8:5] */
    uint16_t occ_inth;
    uint16_t occ_table_sel;
    uint16_t occ_limit;
    uint16_t occ_int_en;
    uint16_t occupancy;
    uint16_t status_flags;  /* occ_int[0], mode_support[13], wq_state[15:14] */
    uint32_t rsvd8;
    uint64_t op_config[4];
} qebui_wqcfg_regs_t;

typedef struct __attribute__((packed)) qebui_grpcfg_regs {
    uint64_t wqs[4];
    uint64_t engines;
    uint64_t flags;
    uint64_t rsvd[2];
} qebui_grpcfg_regs_t;

/* Accessors for wqcfg_regs */
#define WQCFG_MODE(w)           (((w)->flags0) & 1u)
#define WQCFG_BOF(w)            (((w)->flags0 >> 1) & 1u)
#define WQCFG_PRIORITY(w)       (((w)->flags0 >> 4) & 0xFu)
#define WQCFG_PASID(w)          (((w)->flags0 >> 8) & 0xFFFFFu)
#define WQCFG_PASID_EN(w)       (((w)->flags0 >> 28) & 1u)
#define WQCFG_PRIV(w)           (((w)->flags0 >> 29) & 1u)
#define WQCFG_MAX_XFER_SH(w)    (((w)->flags1) & 0x1Fu)
#define WQCFG_MAX_BATCH_SH(w)   (((w)->flags1 >> 5) & 0xFu)
#define WQCFG_STATE(w)          (((w)->status_flags >> 14) & 3u)
#define WQCFG_SET_STATE(w, st)  ((w)->status_flags = (uint16_t)(((w)->status_flags & ~(3u << 14)) | (((st) & 3u) << 14)))
#define WQCFG_SET_MODE_SUP(w, v) ((w)->status_flags = (uint16_t)(((w)->status_flags & ~(1u << 13)) | (((v) & 1u) << 13)))

typedef struct qebui_dwq_accum {
    uint8_t  buf[64];
    uint64_t mask; /* bit i = byte i written */
} qebui_dwq_accum_t;

struct qebui_dsa_device {
    qebui_dsa_config_t   cfg;
    qebui_dsa_host_ops_t ops;
    void                *opaque;

    /* Capability registers (read-only) */
    uint32_t version;
    uint64_t gencap;
    uint64_t wqcap;
    uint64_t grpcap;
    uint64_t engcap;
    uint64_t opcap[4];
    uint64_t table_offset[2];
    uint32_t cmdcap;

    /* Control / status registers */
    uint32_t gencfg;
    uint32_t genctrl;
    uint32_t gensts;
    uint32_t intcause;
    uint32_t cmd;
    uint32_t cmdsts;
    uint64_t swerr[4];
    uint64_t evlcfg[2];
    uint64_t evlstatus;

    /* Config tables */
    qebui_wqcfg_regs_t  wqcfg[QEBUI_DSA_MAX_WQS];
    qebui_grpcfg_regs_t grpcfg[QEBUI_DSA_MAX_GROUPS];
    uint32_t            msix_perm[QEBUI_DSA_MSIX_VECTORS];

    /* Interrupt handle allocation table (handle -> msix vector) */
    bool     int_handle_used[QEBUI_DSA_MSIX_VECTORS];

    /* DWQ 64-byte write accumulators */
    qebui_dwq_accum_t dwq_accum[QEBUI_DSA_MAX_WQS];

    /* Telemetry */
    qebui_dsa_stats_t stats;
};

/* Logging helper */
void qebui_dsa_log(const qebui_dsa_device_t *dev, int level, const char *fmt, ...);

/* Error recording */
void qebui_dsa_record_swerr(qebui_dsa_device_t *dev, uint32_t wq_idx,
                            const qebui_dsa_hw_desc_t *desc, uint8_t err,
                            uint64_t fault_addr, bool fault_rw,
                            uint16_t batch_idx, bool is_batch);

/* Opcode support check */
bool qebui_dsa_op_supported(const qebui_dsa_device_t *dev, uint32_t wq_idx, uint8_t opcode);

/* Engine entry point */
int qebui_dsa_execute_desc(qebui_dsa_device_t *dev, uint32_t wq_idx,
                           const qebui_dsa_hw_desc_t *desc,
                           bool pasid_en, uint32_t pasid, bool is_priv,
                           bool in_batch, uint16_t batch_idx,
                           uint8_t *out_status);

/* CRC32C & T10-DIF helpers */
uint32_t qebui_crc32c_compute(const uint8_t *data, size_t len, uint32_t seed,
                              bool bypass_inv_ref, bool bypass_data_ref);
uint16_t qebui_dif_crc16(const uint8_t *data, size_t len, uint16_t seed);

#endif /* QEBUI_DSA_INTERNAL_H */
