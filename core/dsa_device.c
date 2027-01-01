/*
 * Qebui - Intel DSA Core Device State Machine & BAR0 MMIO Registers
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dsa_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t build_opcap0(void)
{
    uint64_t v = 0;
    v |= (1ULL << QEBUI_DSA_OP_NOOP);
    v |= (1ULL << QEBUI_DSA_OP_BATCH);
    v |= (1ULL << QEBUI_DSA_OP_DRAIN);
    v |= (1ULL << QEBUI_DSA_OP_MEMMOVE);
    v |= (1ULL << QEBUI_DSA_OP_MEMFILL);
    v |= (1ULL << QEBUI_DSA_OP_COMPARE);
    v |= (1ULL << QEBUI_DSA_OP_COMPVAL);
    v |= (1ULL << QEBUI_DSA_OP_CR_DELTA);
    v |= (1ULL << QEBUI_DSA_OP_AP_DELTA);
    v |= (1ULL << QEBUI_DSA_OP_DUALCAST);
    v |= (1ULL << QEBUI_DSA_OP_CRCGEN);
    v |= (1ULL << QEBUI_DSA_OP_COPY_CRC);
    v |= (1ULL << QEBUI_DSA_OP_DIF_CHECK);
    v |= (1ULL << QEBUI_DSA_OP_DIF_INS);
    v |= (1ULL << QEBUI_DSA_OP_DIF_STRP);
    v |= (1ULL << QEBUI_DSA_OP_DIF_UPDT);
    v |= (1ULL << QEBUI_DSA_OP_CFLUSH);
    return v;
}

void qebui_dsa_log(const qebui_dsa_device_t *dev, int level, const char *fmt, ...)
{
    if (!dev || !dev->ops.log) {
        return;
    }
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    dev->ops.log(dev->opaque, level, "%s", buf);
}

void qebui_dsa_default_config(qebui_dsa_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->version         = QEBUI_DSA_VER_2_0;
    cfg->num_wqs         = 8;
    cfg->num_groups      = 4;
    cfg->num_engines     = 4;
    cfg->total_wq_size   = 128;
    cfg->max_xfer_shift  = 30; /* 1 GiB */
    cfg->max_batch_shift = 10; /* 1024 */
    cfg->strict_opcfg    = false;
}

static void init_caps(qebui_dsa_device_t *dev)
{
    const qebui_dsa_config_t *c = &dev->cfg;
    bool is_v2 = (c->version >= QEBUI_DSA_VER_2_0);

    dev->version = c->version;

    /* GENCAP */
    uint64_t gencap = 0;
    gencap |= (0ULL << 0);  /* block_on_fault = 0 (safe for non-PRI guests) */
    gencap |= (1ULL << 1);  /* overlap_copy */
    gencap |= (1ULL << 2);  /* cache_control_mem */
    gencap |= (1ULL << 3);  /* cache_control_cache */
    gencap |= (1ULL << 4);  /* cmd_cap */
    gencap |= (1ULL << 8);  /* dest_readback */
    gencap |= (1ULL << 9);  /* drain_readback */
    gencap |= ((uint64_t)(c->max_xfer_shift & 0x1Fu) << 16);
    gencap |= ((uint64_t)(c->max_batch_shift & 0x0Fu) << 21);
    gencap |= (0ULL << 25); /* max_ims_mult = 0 (MSI-X only) */
    gencap |= (1ULL << 31); /* config_en = 1 (configurable via accel-config) */
    dev->gencap = gencap;

    /* WQCAP: wqcfg_size field = 1 -> 1 << (1 + 5) = 64 bytes per WQCFG */
    uint64_t wqcap = 0;
    wqcap |= ((uint64_t)(c->total_wq_size & 0xFFFFu) << 0);
    wqcap |= ((uint64_t)(c->num_wqs & 0xFFu) << 16);
    wqcap |= ((uint64_t)1u << 24);  /* 64-byte wqcfg stride */
    wqcap |= (1ULL << 48);          /* shared_mode */
    wqcap |= (1ULL << 49);          /* dedicated_mode */
    wqcap |= (1ULL << 50);          /* wq_ats_support */
    wqcap |= (1ULL << 51);          /* priority */
    wqcap |= (1ULL << 52);          /* occupancy */
    wqcap |= (1ULL << 53);          /* occupancy_int */
    if (is_v2) {
        wqcap |= (1ULL << 54);      /* op_config (DSA 2.0) */
    }
    wqcap |= (0ULL << 55);          /* wq_prs_support = 0 */
    dev->wqcap = wqcap;

    /* GRPCAP */
    uint64_t grpcap = 0;
    grpcap |= ((uint64_t)(c->num_groups & 0xFFu) << 0);
    grpcap |= (64ULL << 8);         /* total_rdbufs = 64 */
    grpcap |= (1ULL << 16);         /* rdbuf_ctrl */
    grpcap |= (1ULL << 17);         /* rdbuf_limit */
    grpcap |= (1ULL << 18);         /* progress_limit */
    dev->grpcap = grpcap;

    /* ENGCAP */
    dev->engcap = (uint64_t)(c->num_engines & 0xFFu);

    /* OPCAP (256-bit mask) */
    dev->opcap[0] = build_opcap0();
    dev->opcap[1] = 0;
    dev->opcap[2] = 0;
    dev->opcap[3] = 0;

    /* TABLE_OFFSET (in 0x100-byte units) */
    uint64_t t0 = 0;
    t0 |= ((uint64_t)(QEBUI_GRPCFG_OFFSET / QEBUI_TABLE_MULT) << 0);
    t0 |= ((uint64_t)(QEBUI_WQCFG_OFFSET / QEBUI_TABLE_MULT) << 16);
    t0 |= ((uint64_t)(QEBUI_MSIX_PERM_OFFSET / QEBUI_TABLE_MULT) << 32);
    t0 |= (0ULL << 48); /* no IMS table */
    dev->table_offset[0] = t0;
    dev->table_offset[1] = 0; /* no perfmon table */

    /* CMDCAP: support all standard commands including REQUEST/RELEASE_INT_HANDLE */
    uint32_t cc = 0;
    cc |= (1u << QEBUI_CMD_ENABLE_DEVICE);
    cc |= (1u << QEBUI_CMD_DISABLE_DEVICE);
    cc |= (1u << QEBUI_CMD_DRAIN_ALL);
    cc |= (1u << QEBUI_CMD_ABORT_ALL);
    cc |= (1u << QEBUI_CMD_RESET_DEVICE);
    cc |= (1u << QEBUI_CMD_ENABLE_WQ);
    cc |= (1u << QEBUI_CMD_DISABLE_WQ);
    cc |= (1u << QEBUI_CMD_DRAIN_WQ);
    cc |= (1u << QEBUI_CMD_ABORT_WQ);
    cc |= (1u << QEBUI_CMD_RESET_WQ);
    cc |= (1u << QEBUI_CMD_DRAIN_PASID);
    cc |= (1u << QEBUI_CMD_ABORT_PASID);
    cc |= (1u << QEBUI_CMD_REQUEST_INT_HANDLE);
    cc |= (1u << QEBUI_CMD_RELEASE_INT_HANDLE);
    dev->cmdcap = cc;
}

static void init_wqcfg_defaults(qebui_dsa_device_t *dev, uint32_t idx)
{
    qebui_wqcfg_regs_t *w = &dev->wqcfg[idx];
    memset(w, 0, sizeof(*w));
    w->flags1 = (uint32_t)((dev->cfg.max_xfer_shift & 0x1Fu) |
                           ((dev->cfg.max_batch_shift & 0x0Fu) << 5));
    WQCFG_SET_MODE_SUP(w, 1u); /* supports both shared & dedicated */
    WQCFG_SET_STATE(w, QEBUI_WQ_STATE_DISABLED);
    /* Initialize op_config to full supported opcap mask */
    w->op_config[0] = dev->opcap[0];
    w->op_config[1] = dev->opcap[1];
    w->op_config[2] = dev->opcap[2];
    w->op_config[3] = dev->opcap[3];
}

void qebui_dsa_reset(qebui_dsa_device_t *dev)
{
    if (!dev) {
        return;
    }
    dev->gencfg   = 0;
    dev->genctrl  = 0;
    dev->gensts   = QEBUI_DEV_STATE_DISABLED;
    dev->intcause = 0;
    dev->cmd      = 0;
    dev->cmdsts   = 0;
    memset(dev->swerr, 0, sizeof(dev->swerr));
    memset(dev->evlcfg, 0, sizeof(dev->evlcfg));
    dev->evlstatus = 0;
    memset(dev->grpcfg, 0, sizeof(dev->grpcfg));
    memset(dev->msix_perm, 0, sizeof(dev->msix_perm));
    memset(dev->int_handle_used, 0, sizeof(dev->int_handle_used));
    memset(dev->dwq_accum, 0, sizeof(dev->dwq_accum));

    for (uint32_t i = 0; i < QEBUI_DSA_MAX_WQS; i++) {
        init_wqcfg_defaults(dev, i);
    }
}

qebui_dsa_device_t *qebui_dsa_create(const qebui_dsa_config_t *cfg,
                                     const qebui_dsa_host_ops_t *ops,
                                     void *opaque)
{
    qebui_dsa_device_t *dev = (qebui_dsa_device_t *)calloc(1, sizeof(*dev));
    if (!dev) {
        return NULL;
    }

    if (cfg) {
        dev->cfg = *cfg;
    } else {
        qebui_dsa_default_config(&dev->cfg);
    }

    /* Clamp parameters safely */
    if (dev->cfg.version != QEBUI_DSA_VER_1_0 && dev->cfg.version != QEBUI_DSA_VER_2_0) {
        dev->cfg.version = QEBUI_DSA_VER_2_0;
    }
    if (dev->cfg.num_wqs == 0 || dev->cfg.num_wqs > QEBUI_DSA_MAX_WQS) {
        dev->cfg.num_wqs = QEBUI_DSA_MAX_WQS;
    }
    if (dev->cfg.num_groups == 0 || dev->cfg.num_groups > QEBUI_DSA_MAX_GROUPS) {
        dev->cfg.num_groups = QEBUI_DSA_MAX_GROUPS;
    }
    if (dev->cfg.num_engines == 0 || dev->cfg.num_engines > QEBUI_DSA_MAX_ENGINES) {
        dev->cfg.num_engines = 4;
    }
    if (dev->cfg.total_wq_size == 0) {
        dev->cfg.total_wq_size = 128;
    }
    if (dev->cfg.max_xfer_shift == 0 || dev->cfg.max_xfer_shift > 31) {
        dev->cfg.max_xfer_shift = 30;
    }
    if (dev->cfg.max_batch_shift == 0 || dev->cfg.max_batch_shift > 15) {
        dev->cfg.max_batch_shift = 10;
    }

    if (ops) {
        dev->ops = *ops;
    }
    dev->opaque = opaque;

    init_caps(dev);
    qebui_dsa_reset(dev);

    qebui_dsa_log(dev, QEBUI_LOG_INFO,
                  "Qebui DSA v%x created (wqs=%u groups=%u engines=%u)",
                  dev->version, dev->cfg.num_wqs, dev->cfg.num_groups, dev->cfg.num_engines);
    return dev;
}

void qebui_dsa_destroy(qebui_dsa_device_t *dev)
{
    free(dev);
}

uint32_t qebui_dsa_get_bar2_size(const qebui_dsa_device_t *dev)
{
    if (!dev) {
        return QEBUI_DSA_MAX_WQS * QEBUI_DSA_WQ_PORTAL_STRIDE;
    }
    return dev->cfg.num_wqs * QEBUI_DSA_WQ_PORTAL_STRIDE;
}

uint32_t qebui_dsa_get_version(const qebui_dsa_device_t *dev)
{
    return dev ? dev->version : 0;
}

uint32_t qebui_dsa_get_device_state(const qebui_dsa_device_t *dev)
{
    return dev ? (dev->gensts & 3u) : 0;
}

uint32_t qebui_dsa_get_wq_state(const qebui_dsa_device_t *dev, uint32_t wq_idx)
{
    if (!dev || wq_idx >= dev->cfg.num_wqs) {
        return 0;
    }
    return WQCFG_STATE(&dev->wqcfg[wq_idx]);
}

uint32_t qebui_dsa_get_wq_mode(const qebui_dsa_device_t *dev, uint32_t wq_idx)
{
    if (!dev || wq_idx >= dev->cfg.num_wqs) {
        return 0;
    }
    return WQCFG_MODE(&dev->wqcfg[wq_idx]);
}

void qebui_dsa_get_stats(const qebui_dsa_device_t *dev, qebui_dsa_stats_t *out)
{
    if (!dev || !out) {
        return;
    }
    *out = dev->stats;
}

bool qebui_dsa_op_supported(const qebui_dsa_device_t *dev, uint32_t wq_idx, uint8_t opcode)
{
    uint32_t word = opcode / 64u;
    uint32_t bit  = opcode % 64u;
    if (word >= 4u) {
        return false;
    }
    if (!((dev->opcap[word] >> bit) & 1ULL)) {
        return false;
    }
    if (dev->cfg.strict_opcfg && dev->version >= QEBUI_DSA_VER_2_0 && wq_idx < dev->cfg.num_wqs) {
        if (!((dev->wqcfg[wq_idx].op_config[word] >> bit) & 1ULL)) {
            return false;
        }
    }
    return true;
}

void qebui_dsa_record_swerr(qebui_dsa_device_t *dev, uint32_t wq_idx,
                            const qebui_dsa_hw_desc_t *desc, uint8_t err,
                            uint64_t fault_addr, bool fault_rw,
                            uint16_t batch_idx, bool is_batch)
{
    bool already_valid = (dev->swerr[0] & QEBUI_SWERR_VALID) != 0;
    if (already_valid) {
        dev->swerr[0] |= QEBUI_SWERR_OVERFLOW;
    } else {
        uint64_t w0 = QEBUI_SWERR_VALID | QEBUI_SWERR_WQ_IDX_VALID;
        if (desc) {
            w0 |= QEBUI_SWERR_DESC_VALID;
            w0 |= ((uint64_t)QEBUI_DESC_OPCODE(desc) << 32);
            w0 |= ((uint64_t)QEBUI_DESC_PASID(desc) << 40);
            if (QEBUI_DESC_PRIV(desc)) {
                w0 |= QEBUI_SWERR_PRIV;
            }
        }
        if (is_batch) {
            w0 |= QEBUI_SWERR_BATCH;
        }
        if (fault_rw) {
            w0 |= QEBUI_SWERR_FAULT_RW;
        }
        w0 |= ((uint64_t)err << 8);
        w0 |= ((uint64_t)(wq_idx & 0xFFu) << 16);
        dev->swerr[0] = w0;
        dev->swerr[1] = (uint64_t)batch_idx;
        dev->swerr[2] = fault_addr;
        dev->swerr[3] = 0;
    }

    dev->intcause |= QEBUI_INTC_ERR;
    if ((dev->genctrl & QEBUI_GENCTRL_SOFTERR_INT) && dev->ops.trigger_msix) {
        dev->stats.msix_raised++;
        dev->ops.trigger_msix(dev->opaque, 0);
    }
}

static void execute_command(qebui_dsa_device_t *dev, uint32_t raw_cmd)
{
    uint32_t operand = raw_cmd & 0xFFFFFu;
    uint32_t cmd     = (raw_cmd >> 20) & 0x1Fu;
    bool     int_req = (raw_cmd >> 31) != 0;

    uint8_t  err = QEBUI_CMDSTS_SUCCESS;
    uint16_t res = 0;

    dev->cmd = raw_cmd;
    dev->stats.commands_executed++;

    switch (cmd) {
    case QEBUI_CMD_ENABLE_DEVICE:
        if ((dev->gensts & 3u) == QEBUI_DEV_STATE_ENABLED) {
            err = QEBUI_CMDSTS_ERR_DEV_ENABLED;
        } else {
            dev->gensts = QEBUI_DEV_STATE_ENABLED;
        }
        break;

    case QEBUI_CMD_DISABLE_DEVICE:
        if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED) {
            err = QEBUI_CMDSTS_ERR_DIS_DEV_EN;
        } else {
            for (uint32_t i = 0; i < dev->cfg.num_wqs; i++) {
                WQCFG_SET_STATE(&dev->wqcfg[i], QEBUI_WQ_STATE_DISABLED);
            }
            dev->gensts = QEBUI_DEV_STATE_DISABLED;
        }
        break;

    case QEBUI_CMD_DRAIN_ALL:
    case QEBUI_CMD_ABORT_ALL:
    case QEBUI_CMD_DRAIN_PASID:
    case QEBUI_CMD_ABORT_PASID:
        /* Synchronous engine: no in-flight work remains */
        break;

    case QEBUI_CMD_RESET_DEVICE:
        qebui_dsa_reset(dev);
        break;

    case QEBUI_CMD_ENABLE_WQ: {
        /* ENABLE_WQ takes WQ index directly in operand */
        uint32_t wq_idx = operand;
        if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED) {
            err = QEBUI_CMDSTS_ERR_DEV_NOTEN;
        } else if (wq_idx >= dev->cfg.num_wqs) {
            err = QEBUI_CMDSTS_INVAL_WQIDX;
        } else if (WQCFG_STATE(&dev->wqcfg[wq_idx]) == QEBUI_WQ_STATE_ENABLED) {
            err = QEBUI_CMDSTS_ERR_WQ_ENABLED;
        } else if (dev->wqcfg[wq_idx].wq_size == 0 ||
                   dev->wqcfg[wq_idx].wq_size > dev->cfg.total_wq_size) {
            err = QEBUI_CMDSTS_ERR_WQ_SIZE;
        } else {
            WQCFG_SET_STATE(&dev->wqcfg[wq_idx], QEBUI_WQ_STATE_ENABLED);
        }
        break;
    }

    case QEBUI_CMD_DISABLE_WQ:
    case QEBUI_CMD_DRAIN_WQ:
    case QEBUI_CMD_ABORT_WQ:
    case QEBUI_CMD_RESET_WQ: {
        /* Per Linux idxd: operand = BIT(wq_id % 16) | ((wq_id / 16) << 16) */
        if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED) {
            err = QEBUI_CMDSTS_ERR_DEV_NOT_EN;
            break;
        }
        uint32_t mask = operand & 0xFFFFu;
        uint32_t bank = (operand >> 16) & 0xFu;
        bool matched = false;
        for (uint32_t b = 0; b < 16u; b++) {
            if (!(mask & (1u << b))) {
                continue;
            }
            uint32_t wq_idx = bank * 16u + b;
            if (wq_idx >= dev->cfg.num_wqs) {
                err = QEBUI_CMDSTS_INVAL_WQIDX;
                break;
            }
            matched = true;
            if (cmd == QEBUI_CMD_DISABLE_WQ) {
                WQCFG_SET_STATE(&dev->wqcfg[wq_idx], QEBUI_WQ_STATE_DISABLED);
            } else if (cmd == QEBUI_CMD_RESET_WQ) {
                init_wqcfg_defaults(dev, wq_idx);
            }
            dev->dwq_accum[wq_idx].mask = 0;
        }
        if (!matched && err == QEBUI_CMDSTS_SUCCESS) {
            err = QEBUI_CMDSTS_INVAL_WQIDX;
        }
        break;
    }

    case QEBUI_CMD_REQUEST_INT_HANDLE: {
        if (operand & QEBUI_CMD_INT_HANDLE_IMS) {
            err = QEBUI_CMDSTS_ERR_NO_HANDLE;
            break;
        }
        uint32_t idx = operand & 0xFFFFu;
        if (idx >= QEBUI_DSA_MSIX_VECTORS) {
            err = QEBUI_CMDSTS_ERR_INVAL_INT_IDX;
            break;
        }
        dev->int_handle_used[idx] = true;
        res = (uint16_t)idx;
        break;
    }

    case QEBUI_CMD_RELEASE_INT_HANDLE: {
        uint32_t h = operand & 0xFFFFu;
        if (h < QEBUI_DSA_MSIX_VECTORS) {
            dev->int_handle_used[h] = false;
        }
        break;
    }

    default:
        err = QEBUI_CMDSTS_INVAL_CMD;
        break;
    }

    /* Command completes synchronously: active bit = 0 */
    dev->cmdsts = ((uint32_t)err) | ((uint32_t)res << QEBUI_CMDSTS_RES_SHIFT);

    if (int_req) {
        dev->intcause |= QEBUI_INTC_CMD;
        if (dev->ops.trigger_msix) {
            dev->stats.msix_raised++;
            dev->ops.trigger_msix(dev->opaque, 0);
        }
    }
}

/* ---------------- Generic byte-slice helpers for BAR0 tables ---------------- */

static uint64_t read_bytes(const void *base, size_t total, size_t off, unsigned size)
{
    uint64_t val = 0;
    if (off >= total) {
        return 0;
    }
    size_t n = size;
    if (off + n > total) {
        n = total - off;
    }
    memcpy(&val, (const uint8_t *)base + off, n);
    return val;
}

static void write_bytes(void *base, size_t total, size_t off, uint64_t val, unsigned size)
{
    if (off >= total) {
        return;
    }
    size_t n = size;
    if (off + n > total) {
        n = total - off;
    }
    memcpy((uint8_t *)base + off, &val, n);
}

static uint64_t read_reg_u64(uint64_t reg, uint64_t off_in_reg, unsigned size)
{
    if (off_in_reg >= 8) {
        return 0;
    }
    uint64_t v = reg >> (off_in_reg * 8u);
    if (size >= 8) {
        return v;
    }
    return v & ((1ULL << (size * 8u)) - 1ULL);
}

uint64_t qebui_dsa_bar0_read(qebui_dsa_device_t *dev, uint64_t offset, unsigned size)
{
    if (!dev || size == 0 || size > 8) {
        return 0;
    }

    /* Config tables */
    if (offset >= QEBUI_GRPCFG_OFFSET &&
        offset < QEBUI_GRPCFG_OFFSET + QEBUI_DSA_MAX_GROUPS * QEBUI_GRPCFG_STRIDE) {
        return read_bytes(dev->grpcfg, sizeof(dev->grpcfg),
                          (size_t)(offset - QEBUI_GRPCFG_OFFSET), size);
    }
    if (offset >= QEBUI_WQCFG_OFFSET &&
        offset < QEBUI_WQCFG_OFFSET + QEBUI_DSA_MAX_WQS * QEBUI_WQCFG_STRIDE) {
        return read_bytes(dev->wqcfg, sizeof(dev->wqcfg),
                          (size_t)(offset - QEBUI_WQCFG_OFFSET), size);
    }
    if (offset >= QEBUI_MSIX_PERM_OFFSET &&
        offset < QEBUI_MSIX_PERM_OFFSET + QEBUI_DSA_MSIX_VECTORS * QEBUI_MSIX_PERM_STRIDE) {
        size_t rel = (size_t)(offset - QEBUI_MSIX_PERM_OFFSET);
        uint32_t idx = (uint32_t)(rel / QEBUI_MSIX_PERM_STRIDE);
        size_t sub = rel % QEBUI_MSIX_PERM_STRIDE;
        if (idx < QEBUI_DSA_MSIX_VECTORS && sub < 4) {
            return read_reg_u64(dev->msix_perm[idx], sub, size);
        }
        return 0;
    }

    /* Scalar & array registers */
    if (offset < 0x008u) {
        return read_reg_u64(dev->version, offset, size);
    }
    if (offset >= QEBUI_REG_GENCAP && offset < QEBUI_REG_GENCAP + 8u) {
        return read_reg_u64(dev->gencap, offset - QEBUI_REG_GENCAP, size);
    }
    if (offset >= QEBUI_REG_WQCAP && offset < QEBUI_REG_WQCAP + 8u) {
        return read_reg_u64(dev->wqcap, offset - QEBUI_REG_WQCAP, size);
    }
    if (offset >= QEBUI_REG_GRPCAP && offset < QEBUI_REG_GRPCAP + 8u) {
        return read_reg_u64(dev->grpcap, offset - QEBUI_REG_GRPCAP, size);
    }
    if (offset >= QEBUI_REG_ENGCAP && offset < QEBUI_REG_ENGCAP + 8u) {
        return read_reg_u64(dev->engcap, offset - QEBUI_REG_ENGCAP, size);
    }
    if (offset >= QEBUI_REG_OPCAP && offset < QEBUI_REG_OPCAP + 32u) {
        return read_bytes(dev->opcap, sizeof(dev->opcap),
                          (size_t)(offset - QEBUI_REG_OPCAP), size);
    }
    if (offset >= QEBUI_REG_TABLE_OFFSET && offset < QEBUI_REG_TABLE_OFFSET + 16u) {
        return read_bytes(dev->table_offset, sizeof(dev->table_offset),
                          (size_t)(offset - QEBUI_REG_TABLE_OFFSET), size);
    }
    if (offset >= QEBUI_REG_GENCFG && offset < QEBUI_REG_GENCFG + 4u) {
        return read_reg_u64(dev->gencfg, offset - QEBUI_REG_GENCFG, size);
    }
    if (offset >= QEBUI_REG_GENCTRL && offset < QEBUI_REG_GENCTRL + 4u) {
        return read_reg_u64(dev->genctrl, offset - QEBUI_REG_GENCTRL, size);
    }
    if (offset >= QEBUI_REG_GENSTS && offset < QEBUI_REG_GENSTS + 4u) {
        return read_reg_u64(dev->gensts, offset - QEBUI_REG_GENSTS, size);
    }
    if (offset >= QEBUI_REG_INTCAUSE && offset < QEBUI_REG_INTCAUSE + 4u) {
        return read_reg_u64(dev->intcause, offset - QEBUI_REG_INTCAUSE, size);
    }
    if (offset >= QEBUI_REG_CMD && offset < QEBUI_REG_CMD + 4u) {
        return read_reg_u64(dev->cmd, offset - QEBUI_REG_CMD, size);
    }
    if (offset >= QEBUI_REG_CMDSTS && offset < QEBUI_REG_CMDSTS + 4u) {
        return read_reg_u64(dev->cmdsts, offset - QEBUI_REG_CMDSTS, size);
    }
    if (offset >= QEBUI_REG_CMDCAP && offset < QEBUI_REG_CMDCAP + 4u) {
        return read_reg_u64(dev->cmdcap, offset - QEBUI_REG_CMDCAP, size);
    }
    if (offset >= QEBUI_REG_SWERR && offset < QEBUI_REG_SWERR + 32u) {
        return read_bytes(dev->swerr, sizeof(dev->swerr),
                          (size_t)(offset - QEBUI_REG_SWERR), size);
    }
    if (offset >= QEBUI_REG_EVLCFG && offset < QEBUI_REG_EVLCFG + 16u) {
        return read_bytes(dev->evlcfg, sizeof(dev->evlcfg),
                          (size_t)(offset - QEBUI_REG_EVLCFG), size);
    }
    if (offset >= QEBUI_REG_EVLSTATUS && offset < QEBUI_REG_EVLSTATUS + 8u) {
        return read_reg_u64(dev->evlstatus, offset - QEBUI_REG_EVLSTATUS, size);
    }
    return 0;
}

void qebui_dsa_bar0_write(qebui_dsa_device_t *dev, uint64_t offset,
                          uint64_t value, unsigned size)
{
    if (!dev || size == 0 || size > 8) {
        return;
    }

    /* Config tables */
    if (offset >= QEBUI_GRPCFG_OFFSET &&
        offset < QEBUI_GRPCFG_OFFSET + QEBUI_DSA_MAX_GROUPS * QEBUI_GRPCFG_STRIDE) {
        write_bytes(dev->grpcfg, sizeof(dev->grpcfg),
                    (size_t)(offset - QEBUI_GRPCFG_OFFSET), value, size);
        return;
    }
    if (offset >= QEBUI_WQCFG_OFFSET &&
        offset < QEBUI_WQCFG_OFFSET + QEBUI_DSA_MAX_WQS * QEBUI_WQCFG_STRIDE) {
        size_t rel = (size_t)(offset - QEBUI_WQCFG_OFFSET);
        uint32_t wq_idx = (uint32_t)(rel / QEBUI_WQCFG_STRIDE);
        if (wq_idx < QEBUI_DSA_MAX_WQS) {
            /* Preserve read-only status bits (mode_support & wq_state) in bytes 24-27 */
            uint16_t old_sf = dev->wqcfg[wq_idx].status_flags;
            write_bytes(dev->wqcfg, sizeof(dev->wqcfg), rel, value, size);
            dev->wqcfg[wq_idx].status_flags =
                (uint16_t)((dev->wqcfg[wq_idx].status_flags & 0x1FFEu) | (old_sf & 0xE000u));
            WQCFG_SET_MODE_SUP(&dev->wqcfg[wq_idx], 1u);
        }
        return;
    }
    if (offset >= QEBUI_MSIX_PERM_OFFSET &&
        offset < QEBUI_MSIX_PERM_OFFSET + QEBUI_DSA_MSIX_VECTORS * QEBUI_MSIX_PERM_STRIDE) {
        size_t rel = (size_t)(offset - QEBUI_MSIX_PERM_OFFSET);
        uint32_t idx = (uint32_t)(rel / QEBUI_MSIX_PERM_STRIDE);
        size_t sub = rel % QEBUI_MSIX_PERM_STRIDE;
        if (idx < QEBUI_DSA_MSIX_VECTORS && sub < 4) {
            write_bytes(&dev->msix_perm[idx], sizeof(uint32_t), sub, value, size);
        }
        return;
    }

    /* Writable control registers */
    if (offset == QEBUI_REG_GENCFG && size <= 4) {
        dev->gencfg = (uint32_t)value;
        return;
    }
    if (offset == QEBUI_REG_GENCTRL && size <= 4) {
        dev->genctrl = (uint32_t)value & 0x7u;
        return;
    }
    if (offset == QEBUI_REG_INTCAUSE && size <= 4) {
        /* Write-1-to-clear */
        dev->intcause &= ~((uint32_t)value);
        return;
    }
    if (offset == QEBUI_REG_CMD && size <= 4) {
        execute_command(dev, (uint32_t)value);
        return;
    }
    if (offset == QEBUI_REG_SWERR && (size == 4 || size == 8)) {
        /* Write-1-to-clear VALID/OVERFLOW bits */
        uint64_t ack = value & QEBUI_SWERR_ACK;
        if (ack & QEBUI_SWERR_VALID) {
            dev->swerr[0] &= ~QEBUI_SWERR_VALID;
        }
        if (ack & QEBUI_SWERR_OVERFLOW) {
            dev->swerr[0] &= ~QEBUI_SWERR_OVERFLOW;
        }
        return;
    }
    if (offset >= QEBUI_REG_EVLCFG && offset < QEBUI_REG_EVLCFG + 16u) {
        write_bytes(dev->evlcfg, sizeof(dev->evlcfg),
                    (size_t)(offset - QEBUI_REG_EVLCFG), value, size);
        return;
    }
    if (offset == QEBUI_REG_EVLSTATUS && size <= 4) {
        /* Allow guest to advance head */
        dev->evlstatus = (dev->evlstatus & ~0xFFFFULL) | (value & 0xFFFFULL);
        return;
    }
}
