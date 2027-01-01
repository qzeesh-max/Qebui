/*
 * Qebui - Intel DSA BAR2 Portal Handling (SWQ ENQCMD + DWQ MOVDIR64B)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dsa_internal.h"

#include <string.h>

static uint32_t portal_wq_idx(const qebui_dsa_device_t *dev, uint64_t offset)
{
    uint32_t wq_idx = (uint32_t)(offset / QEBUI_DSA_WQ_PORTAL_STRIDE);
    if (wq_idx >= dev->cfg.num_wqs) {
        return UINT32_MAX;
    }
    return wq_idx;
}

int qebui_dsa_bar2_enqcmd(qebui_dsa_device_t *dev, uint64_t offset,
                          const void *desc64, uint32_t pasid_override,
                          bool pasid_override_valid, bool is_supervisor)
{
    if (!dev || !desc64) {
        return 1; /* retry/reject */
    }

    uint32_t wq_idx = portal_wq_idx(dev, offset);
    if (wq_idx == UINT32_MAX) {
        dev->stats.enqcmd_retried++;
        return 1;
    }

    /* Device and WQ must be enabled */
    if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED) {
        dev->stats.enqcmd_retried++;
        return 1;
    }

    qebui_wqcfg_regs_t *w = &dev->wqcfg[wq_idx];
    if (WQCFG_STATE(w) != QEBUI_WQ_STATE_ENABLED) {
        dev->stats.enqcmd_retried++;
        return 1;
    }

    /* ENQCMD targets shared work queues (mode == 0) */
    if (WQCFG_MODE(w) != QEBUI_WQ_MODE_SHARED) {
        dev->stats.enqcmd_retried++;
        return 1;
    }

    qebui_dsa_hw_desc_t desc;
    memcpy(&desc, desc64, sizeof(desc));

    uint32_t pasid;
    bool pasid_en;
    bool is_priv;

    if (pasid_override_valid) {
        pasid = pasid_override & 0xFFFFFu;
        pasid_en = true;
        is_priv = is_supervisor;
    } else {
        pasid = QEBUI_DESC_PASID(&desc);
        pasid_en = (pasid != 0) || (WQCFG_PASID_EN(w) != 0);
        is_priv = (QEBUI_DESC_PRIV(&desc) != 0) || is_supervisor;
    }

    /* Enforce privilege check for supervisor-only WQs */
    if (WQCFG_PRIV(w) && !is_priv) {
        qebui_dsa_record_swerr(dev, wq_idx, &desc, QEBUI_COMP_PRIV_BAD, 0, false, 0, false);
        dev->stats.enqcmd_retried++;
        return 1;
    }

    dev->stats.enqcmd_accepted++;
    uint8_t status = QEBUI_COMP_NONE;
    qebui_dsa_execute_desc(dev, wq_idx, &desc, pasid_en, pasid, is_priv,
                           false, 0, &status);
    return 0; /* accepted (x86 ZF = 0) */
}

void qebui_dsa_bar2_write(qebui_dsa_device_t *dev, uint64_t offset,
                          const void *data, size_t len)
{
    if (!dev || !data || len == 0) {
        return;
    }

    uint32_t wq_idx = portal_wq_idx(dev, offset);
    if (wq_idx == UINT32_MAX) {
        return;
    }

    /* If a full 64-byte write arrives at 64-byte boundary (MOVDIR64B), submit directly */
    uint64_t in_desc = offset & 0x3Fu;
    if (in_desc == 0 && len == sizeof(qebui_dsa_hw_desc_t)) {
        qebui_wqcfg_regs_t *w = &dev->wqcfg[wq_idx];
        if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED ||
            WQCFG_STATE(w) != QEBUI_WQ_STATE_ENABLED) {
            return;
        }
        qebui_dsa_hw_desc_t desc;
        memcpy(&desc, data, sizeof(desc));
        if (WQCFG_MODE(w) == QEBUI_WQ_MODE_SHARED) {
            (void)qebui_dsa_bar2_enqcmd(dev, offset, &desc, 0, false, false);
            return;
        }
        bool pasid_en = (WQCFG_PASID_EN(w) != 0);
        uint32_t pasid = pasid_en ? WQCFG_PASID(w) : QEBUI_DESC_PASID(&desc);
        bool is_priv = (WQCFG_PRIV(w) != 0);
        dev->stats.dwq_submitted++;
        uint8_t status = QEBUI_COMP_NONE;
        qebui_dsa_execute_desc(dev, wq_idx, &desc, pasid_en, pasid, is_priv,
                               false, 0, &status);
        return;
    }

    /* Accumulate partial writes (e.g. 8x8B or 16x4B from guests without MOVDIR64B) */
    qebui_dwq_accum_t *acc = &dev->dwq_accum[wq_idx];
    const uint8_t *bytes = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        uint64_t pos = (in_desc + i) & 0x3Fu;
        acc->buf[pos] = bytes[i];
        acc->mask |= (1ULL << pos);
    }

    if (acc->mask == UINT64_MAX) {
        qebui_wqcfg_regs_t *w = &dev->wqcfg[wq_idx];
        qebui_dsa_hw_desc_t desc;
        memcpy(&desc, acc->buf, sizeof(desc));
        acc->mask = 0;

        if ((dev->gensts & 3u) != QEBUI_DEV_STATE_ENABLED ||
            WQCFG_STATE(w) != QEBUI_WQ_STATE_ENABLED) {
            return;
        }
        if (WQCFG_MODE(w) == QEBUI_WQ_MODE_SHARED) {
            (void)qebui_dsa_bar2_enqcmd(dev, offset, &desc, 0, false, false);
            return;
        }
        bool pasid_en = (WQCFG_PASID_EN(w) != 0);
        uint32_t pasid = pasid_en ? WQCFG_PASID(w) : QEBUI_DESC_PASID(&desc);
        bool is_priv = (WQCFG_PRIV(w) != 0);
        dev->stats.dwq_submitted++;
        uint8_t status = QEBUI_COMP_NONE;
        qebui_dsa_execute_desc(dev, wq_idx, &desc, pasid_en, pasid, is_priv,
                               false, 0, &status);
    }
}

int qebui_dsa_submit_raw(qebui_dsa_device_t *dev, uint32_t wq_idx,
                         const qebui_dsa_hw_desc_t *desc,
                         bool pasid_en, bool is_priv)
{
    if (!dev || !desc || wq_idx >= dev->cfg.num_wqs) {
        return -1;
    }
    uint8_t status = QEBUI_COMP_NONE;
    uint32_t pasid = QEBUI_DESC_PASID(desc);
    qebui_dsa_execute_desc(dev, wq_idx, desc, pasid_en, pasid, is_priv,
                           false, 0, &status);
    return (int)status;
}
