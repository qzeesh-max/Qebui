/*
 * Qebui - Intel DSA Execution Engine (all 17 DSA 1.0/2.0 opcodes)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "dsa_internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK_SIZE 65536u /* 64 KiB streaming buffer */

static const uint32_t k_dif_block_sizes[4] = { 512u, 520u, 4096u, 4104u };

typedef struct __attribute__((packed)) dif_tag {
    uint16_t guard_be;
    uint16_t app_tag_be;
    uint32_t ref_tag_be;
} dif_tag_t;

static inline uint16_t bswap16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint32_t bswap32(uint32_t v)
{
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}

static int host_read(qebui_dsa_device_t *dev, uint32_t pasid, bool pasid_en,
                     bool priv, uint64_t addr, void *buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    if (!dev->ops.dma_read) {
        return -EIO;
    }
    return dev->ops.dma_read(dev->opaque, pasid, pasid_en, priv, addr, buf, len);
}

static int host_write(qebui_dsa_device_t *dev, uint32_t pasid, bool pasid_en,
                      bool priv, uint64_t addr, const void *buf, size_t len)
{
    if (len == 0) {
        return 0;
    }
    if (!dev->ops.dma_write) {
        return -EIO;
    }
    return dev->ops.dma_write(dev->opaque, pasid, pasid_en, priv, addr, buf, len);
}

static void raise_comp_irq(qebui_dsa_device_t *dev, uint32_t wq_idx,
                           const qebui_dsa_hw_desc_t *desc)
{
    uint32_t flags = QEBUI_DESC_FLAGS(desc);
    if (!(flags & QEBUI_OP_FLAG_RCI)) {
        return;
    }
    if (!dev->ops.trigger_msix) {
        return;
    }
    uint16_t vec = desc->int_handle;
    if (vec == 0 || vec >= QEBUI_DSA_MSIX_VECTORS) {
        vec = (uint16_t)(wq_idx + 1u);
    }
    dev->stats.msix_raised++;
    dev->ops.trigger_msix(dev->opaque, vec);
}

static void write_comp(qebui_dsa_device_t *dev, uint32_t wq_idx,
                       const qebui_dsa_hw_desc_t *desc,
                       bool pasid_en, uint32_t pasid, bool is_priv,
                       const qebui_dsa_comp_rec_t *comp)
{
    uint32_t flags = QEBUI_DESC_FLAGS(desc);
    if (!(flags & QEBUI_OP_FLAG_RCR) || !(flags & QEBUI_OP_FLAG_CRAV)) {
        return;
    }
    if ((desc->completion_addr & 0x1FULL) != 0) {
        qebui_dsa_record_swerr(dev, wq_idx, desc, QEBUI_COMP_CRA_ALIGN,
                               desc->completion_addr, true, 0, false);
        return;
    }
    int rc = host_write(dev, pasid, pasid_en, is_priv,
                        desc->completion_addr, comp, sizeof(*comp));
    if (rc != 0) {
        qebui_dsa_record_swerr(dev, wq_idx, desc, QEBUI_COMP_CRA_XLAT,
                               desc->completion_addr, true, 0, false);
    }
}

static void set_fault(qebui_dsa_device_t *dev, qebui_dsa_comp_rec_t *comp,
                      uint64_t addr, uint32_t completed, bool is_write)
{
    comp->status = (uint8_t)(QEBUI_COMP_PAGE_FAULT_NOBOF |
                             (is_write ? QEBUI_COMP_STATUS_WRITE : 0u));
    comp->bytes_completed = completed;
    comp->fault_addr = addr;
    dev->stats.page_faults++;
}

static bool ranges_overlap(uint64_t a, uint64_t b, uint64_t len)
{
    if (len == 0) {
        return false;
    }
    return (a < b + len) && (b < a + len);
}

/* ---------------- Individual opcode handlers ---------------- */

static void exec_memmove(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                         bool pasid_en, uint32_t pasid, bool is_priv,
                         qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    if (size == 0) {
        comp->status = QEBUI_COMP_SUCCESS;
        return;
    }
    uint8_t *buf = (uint8_t *)malloc(size < CHUNK_SIZE ? size : CHUNK_SIZE);
    if (!buf) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    bool backward = ranges_overlap(d->src_addr, d->dst_addr, size) && (d->dst_addr > d->src_addr);
    uint32_t done = 0;

    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > CHUNK_SIZE) {
            chunk = CHUNK_SIZE;
        }
        uint64_t off = backward ? (uint64_t)(size - done - chunk) : (uint64_t)done;

        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + off, buf, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + off, done, false);
            free(buf);
            return;
        }
        if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + off, buf, chunk) != 0) {
            set_fault(dev, comp, d->dst_addr + off, done, true);
            free(buf);
            return;
        }
        done += chunk;
    }

    free(buf);
    dev->stats.bytes_transferred += size;
    comp->status = QEBUI_COMP_SUCCESS;
}

static void exec_memfill(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                         bool pasid_en, uint32_t pasid, bool is_priv,
                         qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    if (size == 0) {
        comp->status = QEBUI_COMP_SUCCESS;
        return;
    }
    uint32_t bufsz = size < CHUNK_SIZE ? size : CHUNK_SIZE;
    uint8_t *buf = (uint8_t *)malloc(bufsz);
    if (!buf) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint8_t pat[8];
    memcpy(pat, &d->src_addr, 8); /* pattern shares offset with src_addr */
    for (uint32_t i = 0; i < bufsz; i++) {
        buf[i] = pat[i & 7u];
    }

    uint32_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > bufsz) {
            chunk = bufsz;
        }
        /* Re-align pattern if chunk size isn't a multiple of 8 (only last chunk matters) */
        if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + done, buf, chunk) != 0) {
            set_fault(dev, comp, d->dst_addr + done, done, true);
            free(buf);
            return;
        }
        done += chunk;
    }

    free(buf);
    dev->stats.bytes_transferred += size;
    comp->status = QEBUI_COMP_SUCCESS;
}

static void exec_compare(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                         bool pasid_en, uint32_t pasid, bool is_priv,
                         qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    uint32_t bufsz = size < CHUNK_SIZE ? (size ? size : 1u) : CHUNK_SIZE;
    uint8_t *b1 = (uint8_t *)malloc(bufsz);
    uint8_t *b2 = (uint8_t *)malloc(bufsz);
    if (!b1 || !b2) {
        free(b1);
        free(b2);
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint8_t res = 0;
    uint32_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > bufsz) {
            chunk = bufsz;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + done, b1, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + done, done, false);
            free(b1);
            free(b2);
            return;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->dst_addr + done, b2, chunk) != 0) {
            set_fault(dev, comp, d->dst_addr + done, done, false);
            free(b1);
            free(b2);
            return;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            if (b1[i] != b2[i]) {
                res = 1;
                comp->bytes_completed = done + i;
                goto compare_done;
            }
        }
        done += chunk;
    }

compare_done:
    free(b1);
    free(b2);
    comp->result = res;
    if (QEBUI_DESC_FLAGS(d) & QEBUI_OP_FLAG_CR) {
        uint8_t expected = d->op.expected_res;
        comp->status = (res == expected) ? QEBUI_COMP_SUCCESS : QEBUI_COMP_SUCCESS_PRED;
    } else {
        comp->status = QEBUI_COMP_SUCCESS;
    }
    dev->stats.bytes_transferred += (res ? comp->bytes_completed : size);
}

static void exec_compval(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                         bool pasid_en, uint32_t pasid, bool is_priv,
                         qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    uint32_t bufsz = size < CHUNK_SIZE ? (size ? size : 1u) : CHUNK_SIZE;
    uint8_t *buf = (uint8_t *)malloc(bufsz);
    if (!buf) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint8_t pat[8];
    memcpy(pat, &d->dst_addr, 8); /* comp_pattern is at offset 0x18 (dst_addr) */

    uint8_t res = 0;
    uint32_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > bufsz) {
            chunk = bufsz;
        }
        /* src_addr lives at offset 0x10 */
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + done, buf, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + done, done, false);
            free(buf);
            return;
        }
        for (uint32_t i = 0; i < chunk; i++) {
            if (buf[i] != pat[(done + i) & 7u]) {
                res = 1;
                comp->bytes_completed = done + i;
                goto compval_done;
            }
        }
        done += chunk;
    }

compval_done:
    free(buf);
    comp->result = res;
    if (QEBUI_DESC_FLAGS(d) & QEBUI_OP_FLAG_CR) {
        comp->status = (res == d->op.expected_res) ? QEBUI_COMP_SUCCESS : QEBUI_COMP_SUCCESS_PRED;
    } else {
        comp->status = QEBUI_COMP_SUCCESS;
    }
    dev->stats.bytes_transferred += (res ? comp->bytes_completed : size);
}

static void exec_cr_delta(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                          bool pasid_en, uint32_t pasid, bool is_priv,
                          qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    if ((size & 7u) != 0 || (d->src_addr & 7u) != 0 || (d->dst_addr & 7u) != 0) {
        comp->status = QEBUI_COMP_ADDR_ALIGN;
        return;
    }
    uint32_t max_delta = d->op.delta.max_delta_size;
    if (max_delta < sizeof(qebui_delta_record_t) || (max_delta % sizeof(qebui_delta_record_t)) != 0) {
        comp->status = QEBUI_COMP_DR_ERANGE;
        return;
    }
    if (size == 0) {
        comp->result = 0;
        if (QEBUI_DESC_FLAGS(d) & QEBUI_OP_FLAG_CR) {
            uint8_t mask = d->op.delta.expected_res_mask & 0x07u;
            comp->status = ((mask & 0x01u) != 0) ? QEBUI_COMP_SUCCESS : QEBUI_COMP_SUCCESS_PRED;
        } else {
            comp->status = QEBUI_COMP_SUCCESS;
        }
        return;
    }

    uint32_t bufsz = size < CHUNK_SIZE ? size : CHUNK_SIZE;
    uint8_t *b1 = (uint8_t *)malloc(bufsz);
    uint8_t *b2 = (uint8_t *)malloc(bufsz);
    if (!b1 || !b2) {
        free(b1);
        free(b2);
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint32_t written = 0;
    uint32_t done = 0;
    uint8_t result = 0;

    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > bufsz) {
            chunk = bufsz;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + done, b1, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + done, done, false);
            free(b1);
            free(b2);
            return;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->dst_addr + done, b2, chunk) != 0) {
            set_fault(dev, comp, d->dst_addr + done, done, false);
            free(b1);
            free(b2);
            return;
        }
        uint32_t nwords = chunk / 8u;
        for (uint32_t i = 0; i < nwords; i++) {
            uint64_t w1, w2;
            memcpy(&w1, b1 + i * 8u, 8);
            memcpy(&w2, b2 + i * 8u, 8);
            if (w1 != w2) {
                if (written + sizeof(qebui_delta_record_t) > max_delta) {
                    result = 2; /* overflow: max_delta_size reached */
                    comp->bytes_completed = done + i * 8u;
                    goto delta_done;
                }
                qebui_delta_record_t rec;
                rec.offset = (uint16_t)((done / 8u) + i);
                rec.data = w2;
                if (host_write(dev, pasid, pasid_en, is_priv,
                               d->op.delta.delta_addr + written, &rec, sizeof(rec)) != 0) {
                    set_fault(dev, comp, d->op.delta.delta_addr + written, done, true);
                    free(b1);
                    free(b2);
                    return;
                }
                written += (uint32_t)sizeof(rec);
                result = 1;
            }
        }
        done += chunk;
    }

delta_done:
    free(b1);
    free(b2);
    comp->result = result;
    comp->op.delta_rec_size = written;
    if (QEBUI_DESC_FLAGS(d) & QEBUI_OP_FLAG_CR) {
        uint8_t mask = d->op.delta.expected_res_mask & 0x07u;
        comp->status = ((mask & (1u << result)) != 0) ? QEBUI_COMP_SUCCESS : QEBUI_COMP_SUCCESS_PRED;
    } else {
        comp->status = QEBUI_COMP_SUCCESS;
    }
    dev->stats.bytes_transferred += size;
}

static void exec_ap_delta(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                          bool pasid_en, uint32_t pasid, bool is_priv,
                          qebui_dsa_comp_rec_t *comp)
{
    uint32_t rec_size = d->op.delta_rec_size;
    if ((rec_size % sizeof(qebui_delta_record_t)) != 0) {
        comp->status = QEBUI_COMP_DR_ERANGE;
        return;
    }
    if ((d->dst_addr & 7u) != 0) {
        comp->status = QEBUI_COMP_ADDR_ALIGN;
        return;
    }

    uint32_t count = rec_size / (uint32_t)sizeof(qebui_delta_record_t);
    int32_t prev_off = -1;
    for (uint32_t i = 0; i < count; i++) {
        qebui_delta_record_t rec;
        uint64_t raddr = d->src_addr + (uint64_t)i * sizeof(rec);
        if (host_read(dev, pasid, pasid_en, is_priv, raddr, &rec, sizeof(rec)) != 0) {
            set_fault(dev, comp, raddr, i * (uint32_t)sizeof(rec), false);
            return;
        }
        if ((int32_t)rec.offset <= prev_off) {
            comp->status = QEBUI_COMP_DR_OFFSET_NOINC;
            comp->bytes_completed = i * (uint32_t)sizeof(rec);
            return;
        }
        if ((uint32_t)rec.offset * 8u >= d->xfer_size) {
            comp->status = QEBUI_COMP_DR_OFFSET_ERANGE;
            comp->bytes_completed = i * (uint32_t)sizeof(rec);
            return;
        }
        prev_off = (int32_t)rec.offset;

        uint64_t dst = d->dst_addr + (uint64_t)rec.offset * 8u;
        if (host_write(dev, pasid, pasid_en, is_priv, dst, &rec.data, 8) != 0) {
            set_fault(dev, comp, dst, i * (uint32_t)sizeof(rec), true);
            return;
        }
    }

    comp->status = QEBUI_COMP_SUCCESS;
    dev->stats.bytes_transferred += (uint64_t)count * 8u;
}

static void exec_dualcast(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                          bool pasid_en, uint32_t pasid, bool is_priv,
                          qebui_dsa_comp_rec_t *comp)
{
    uint64_t dst1 = d->dst_addr;
    uint64_t dst2 = d->op.dest2;
    if ((dst1 & 0xFFFu) != (dst2 & 0xFFFu)) {
        comp->status = QEBUI_COMP_DCAST_ERR;
        return;
    }
    uint32_t size = d->xfer_size;
    if (size == 0) {
        comp->status = QEBUI_COMP_SUCCESS;
        return;
    }
    uint8_t *buf = (uint8_t *)malloc(size < CHUNK_SIZE ? size : CHUNK_SIZE);
    if (!buf) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }
    uint32_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > CHUNK_SIZE) {
            chunk = CHUNK_SIZE;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + done, buf, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + done, done, false);
            free(buf);
            return;
        }
        if (host_write(dev, pasid, pasid_en, is_priv, dst1 + done, buf, chunk) != 0) {
            set_fault(dev, comp, dst1 + done, done, true);
            free(buf);
            return;
        }
        if (host_write(dev, pasid, pasid_en, is_priv, dst2 + done, buf, chunk) != 0) {
            set_fault(dev, comp, dst2 + done, done, true);
            free(buf);
            return;
        }
        done += chunk;
    }
    free(buf);
    dev->stats.bytes_transferred += (uint64_t)size * 2u;
    comp->status = QEBUI_COMP_SUCCESS;
}

static void exec_crc(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                     bool pasid_en, uint32_t pasid, bool is_priv,
                     bool do_copy, qebui_dsa_comp_rec_t *comp)
{
    uint32_t flags = QEBUI_DESC_FLAGS(d);
    bool bypass_inv_ref = (flags & QEBUI_CRC_FLAG_BYPASS_INVREF) != 0;
    bool bypass_data_ref = (flags & QEBUI_CRC_FLAG_BYPASS_DATREF) != 0;
    uint32_t seed = d->op.crc.crc_seed;

    if (flags & QEBUI_CRC_FLAG_READ_SEED) {
        if (host_read(dev, pasid, pasid_en, is_priv, d->op.crc.seed_addr, &seed, 4) != 0) {
            set_fault(dev, comp, d->op.crc.seed_addr, 0, false);
            return;
        }
    }

    uint32_t size = d->xfer_size;
    if (size == 0) {
        comp->op.crc_val = (uint64_t)seed;
        comp->status = QEBUI_COMP_SUCCESS;
        return;
    }

    uint8_t *buf = (uint8_t *)malloc(size < CHUNK_SIZE ? size : CHUNK_SIZE);
    if (!buf) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint32_t crc = seed;
    uint32_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done;
        if (chunk > CHUNK_SIZE) {
            chunk = CHUNK_SIZE;
        }
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + done, buf, chunk) != 0) {
            set_fault(dev, comp, d->src_addr + done, done, false);
            free(buf);
            return;
        }
        /* Chain CRC across chunks with current seed */
        crc = qebui_crc32c_compute(buf, chunk, crc, bypass_inv_ref, bypass_data_ref);
        if (do_copy) {
            if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + done, buf, chunk) != 0) {
                set_fault(dev, comp, d->dst_addr + done, done, true);
                free(buf);
                return;
            }
        }
        done += chunk;
    }

    free(buf);
    comp->op.crc_val = (uint64_t)crc;
    comp->status = QEBUI_COMP_SUCCESS;
    dev->stats.bytes_transferred += size;
}

static void exec_dif_check(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                           bool pasid_en, uint32_t pasid, bool is_priv,
                           bool do_strip, qebui_dsa_comp_rec_t *comp)
{
    uint8_t sflags = d->op.dif_chk.src_dif_flags;
    uint8_t opflags = d->op.dif_chk.dif_chk_flags;
    uint32_t blk_sz = k_dif_block_sizes[opflags & QEBUI_DIF_BLK_SIZE_MASK];
    uint32_t step = blk_sz + 8u;
    uint32_t size = d->xfer_size;
    if ((size % step) != 0) {
        comp->status = QEBUI_COMP_XFER_ERANGE;
        return;
    }
    uint32_t blocks = size / step;
    uint16_t crc_seed = (opflags & QEBUI_DIF_FLAG_INV_CRC_SEED) ? 0xFFFFu : 0u;
    bool inv_res = (opflags & QEBUI_DIF_FLAG_INV_CRC_RES) != 0;
    bool chk_guard = !(sflags & QEBUI_DIF_SRC_GUARD_DIS);
    bool chk_ref = !(sflags & QEBUI_DIF_SRC_REF_DIS);
    uint32_t ref_inc = (sflags & QEBUI_DIF_SRC_FIX_REF) ? 0u : 1u;
    uint16_t app_inc = (sflags & QEBUI_DIF_SRC_INC_APP) ? 1u : 0u;
    uint32_t ref_tag = d->op.dif_chk.chk_ref_tag_seed;
    uint16_t app_tag = d->op.dif_chk.chk_app_tag_seed;
    uint16_t app_mask = (uint16_t)(~d->op.dif_chk.chk_app_tag_mask);

    uint8_t *blk = (uint8_t *)malloc(step);
    if (!blk) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint64_t src_off = 0, dst_off = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + src_off, blk, step) != 0) {
            set_fault(dev, comp, d->src_addr + src_off, (uint32_t)src_off, false);
            free(blk);
            return;
        }
        dif_tag_t tag;
        memcpy(&tag, blk + blk_sz, sizeof(tag));

        uint64_t raw_tag;
        memcpy(&raw_tag, blk + blk_sz, 8);
        if ((sflags & QEBUI_DIF_SRC_F_DETECT_ALL) && (sflags & QEBUI_DIF_SRC_F_DETECT_ERR) &&
            raw_tag == UINT64_MAX) {
            comp->status = QEBUI_COMP_DIF_ERR;
            comp->result = QEBUI_DIF_ERR_ALL_F;
            comp->bytes_completed = (uint32_t)src_off;
            free(blk);
            return;
        }

        bool f_tags = (sflags & QEBUI_DIF_SRC_F_DETECT_TAGS) &&
                      tag.app_tag_be == 0xFFFFu && tag.ref_tag_be == 0xFFFFFFFFu;
        bool f_app = (sflags & QEBUI_DIF_SRC_F_DETECT_APP) &&
                     tag.app_tag_be == 0xFFFFu;
        uint8_t err = 0;
        if (!f_tags && !f_app) {
            if (chk_guard) {
                uint16_t crc = qebui_dif_crc16(blk, blk_sz, crc_seed);
                if (inv_res) {
                    crc = (uint16_t)(~crc);
                }
                if (bswap16(crc) != tag.guard_be) {
                    err |= QEBUI_DIF_ERR_GUARD;
                }
            }
            if (chk_ref && bswap32(ref_tag) != tag.ref_tag_be) {
                err |= QEBUI_DIF_ERR_REF_TAG;
            }
            if (app_mask != 0 && (bswap16(tag.app_tag_be) & app_mask) != (app_tag & app_mask)) {
                err |= QEBUI_DIF_ERR_APP_TAG;
            }
        }
        if (err != 0) {
            comp->status = QEBUI_COMP_DIF_ERR;
            comp->result = err;
            comp->bytes_completed = (uint32_t)src_off;
            free(blk);
            return;
        }

        if (do_strip) {
            if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + dst_off, blk, blk_sz) != 0) {
                set_fault(dev, comp, d->dst_addr + dst_off, (uint32_t)src_off, true);
                free(blk);
                return;
            }
            dst_off += blk_sz;
        }
        src_off += step;
        ref_tag += ref_inc;
        app_tag = (uint16_t)(app_tag + app_inc);
    }

    free(blk);
    comp->op.dif_chk.ref_tag = ref_tag;
    comp->op.dif_chk.app_tag_mask = d->op.dif_chk.chk_app_tag_mask;
    comp->op.dif_chk.app_tag = app_tag;
    comp->status = QEBUI_COMP_SUCCESS;
    dev->stats.bytes_transferred += size;
}

static void exec_dif_ins(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                         bool pasid_en, uint32_t pasid, bool is_priv,
                         qebui_dsa_comp_rec_t *comp)
{
    uint8_t dflags = d->op.dif_ins.dest_dif_flags;
    uint8_t opflags = d->op.dif_ins.dif_ins_flags;
    uint32_t blk_sz = k_dif_block_sizes[opflags & QEBUI_DIF_BLK_SIZE_MASK];
    uint32_t step = blk_sz + 8u;
    uint32_t size = d->xfer_size;
    if ((size % blk_sz) != 0) {
        comp->status = QEBUI_COMP_XFER_ERANGE;
        return;
    }
    uint32_t blocks = size / blk_sz;
    uint16_t crc_seed = (opflags & QEBUI_DIF_FLAG_INV_CRC_SEED) ? 0xFFFFu : 0u;
    bool inv_res = (opflags & QEBUI_DIF_FLAG_INV_CRC_RES) != 0;
    uint32_t ref_inc = (dflags & QEBUI_DIF_DST_FIX_REF) ? 0u : 1u;
    uint16_t app_inc = (dflags & QEBUI_DIF_DST_INC_APP) ? 1u : 0u;
    uint32_t ref_tag = d->op.dif_ins.ins_ref_tag_seed;
    uint16_t app_tag = d->op.dif_ins.ins_app_tag_seed;

    uint8_t *blk = (uint8_t *)malloc(step);
    if (!blk) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint64_t src_off = 0, dst_off = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + src_off, blk, blk_sz) != 0) {
            set_fault(dev, comp, d->src_addr + src_off, (uint32_t)src_off, false);
            free(blk);
            return;
        }
        uint16_t crc = qebui_dif_crc16(blk, blk_sz, crc_seed);
        if (inv_res) {
            crc = (uint16_t)(~crc);
        }
        dif_tag_t tag;
        uint16_t app_mask = (uint16_t)(~d->op.dif_ins.ins_app_tag_mask);
        tag.guard_be = bswap16(crc);
        tag.app_tag_be = bswap16((uint16_t)(app_tag & app_mask));
        tag.ref_tag_be = bswap32(ref_tag);
        memcpy(blk + blk_sz, &tag, sizeof(tag));

        if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + dst_off, blk, step) != 0) {
            set_fault(dev, comp, d->dst_addr + dst_off, (uint32_t)src_off, true);
            free(blk);
            return;
        }
        src_off += blk_sz;
        dst_off += step;
        ref_tag += ref_inc;
        app_tag = (uint16_t)(app_tag + app_inc);
    }

    free(blk);
    comp->op.dif_ins.ref_tag = ref_tag;
    comp->op.dif_ins.app_tag_mask = d->op.dif_ins.ins_app_tag_mask;
    comp->op.dif_ins.app_tag = app_tag;
    comp->status = QEBUI_COMP_SUCCESS;
    dev->stats.bytes_transferred += size;
}

static void exec_dif_updt(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                          bool pasid_en, uint32_t pasid, bool is_priv,
                          qebui_dsa_comp_rec_t *comp)
{
    uint8_t sflags = d->op.dif_upd.src_upd_flags;
    uint8_t dflags = d->op.dif_upd.upd_dest_flags;
    uint8_t opflags = d->op.dif_upd.dif_upd_flags;
    uint32_t blk_sz = k_dif_block_sizes[opflags & QEBUI_DIF_BLK_SIZE_MASK];
    uint32_t step = blk_sz + 8u;
    uint32_t size = d->xfer_size;
    if ((size % step) != 0) {
        comp->status = QEBUI_COMP_XFER_ERANGE;
        return;
    }
    uint32_t blocks = size / step;
    uint16_t crc_seed = (opflags & QEBUI_DIF_FLAG_INV_CRC_SEED) ? 0xFFFFu : 0u;
    bool inv_res = (opflags & QEBUI_DIF_FLAG_INV_CRC_RES) != 0;
    bool chk_guard = !(sflags & QEBUI_DIF_SRC_GUARD_DIS);
    bool chk_ref = !(sflags & QEBUI_DIF_SRC_REF_DIS);
    uint32_t s_ref = d->op.dif_upd.src_ref_tag_seed;
    uint16_t s_app = d->op.dif_upd.src_app_tag_seed;
    uint16_t s_mask = (uint16_t)(~d->op.dif_upd.src_app_tag_mask);
    uint32_t d_ref = d->op.dif_upd.dest_ref_tag_seed;
    uint16_t d_app = d->op.dif_upd.dest_app_tag_seed;
    uint32_t s_ref_inc = (sflags & QEBUI_DIF_SRC_FIX_REF) ? 0u : 1u;
    uint16_t s_app_inc = (sflags & QEBUI_DIF_SRC_INC_APP) ? 1u : 0u;
    uint32_t d_ref_inc = (dflags & QEBUI_DIF_DST_FIX_REF) ? 0u : 1u;
    uint16_t d_app_inc = (dflags & QEBUI_DIF_DST_INC_APP) ? 1u : 0u;
    bool pass_guard = (dflags & QEBUI_DIF_DST_GUARD_PASS) != 0;
    bool pass_app = (dflags & QEBUI_DIF_DST_APP_PASS) != 0;
    bool pass_ref = (dflags & QEBUI_DIF_DST_REF_PASS) != 0;

    uint8_t *blk = (uint8_t *)malloc(step);
    if (!blk) {
        comp->status = QEBUI_COMP_HW_ERR1;
        return;
    }

    uint64_t off = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        if (host_read(dev, pasid, pasid_en, is_priv, d->src_addr + off, blk, step) != 0) {
            set_fault(dev, comp, d->src_addr + off, (uint32_t)off, false);
            free(blk);
            return;
        }
        dif_tag_t tag;
        memcpy(&tag, blk + blk_sz, sizeof(tag));
        bool f_tags = (sflags & QEBUI_DIF_SRC_F_DETECT_TAGS) &&
                      tag.app_tag_be == 0xFFFFu && tag.ref_tag_be == 0xFFFFFFFFu;
        bool f_app = (sflags & QEBUI_DIF_SRC_F_DETECT_APP) &&
                     tag.app_tag_be == 0xFFFFu;
        uint8_t err = 0;
        if (!f_tags && !f_app) {
            if (chk_guard) {
                uint16_t crc = qebui_dif_crc16(blk, blk_sz, crc_seed);
                if (inv_res) {
                    crc = (uint16_t)(~crc);
                }
                if (bswap16(crc) != tag.guard_be) {
                    err |= QEBUI_DIF_ERR_GUARD;
                }
            }
            if (chk_ref && bswap32(s_ref) != tag.ref_tag_be) {
                err |= QEBUI_DIF_ERR_REF_TAG;
            }
            if (s_mask != 0 && (bswap16(tag.app_tag_be) & s_mask) != (s_app & s_mask)) {
                err |= QEBUI_DIF_ERR_APP_TAG;
            }
        }
        if (err != 0) {
            comp->status = QEBUI_COMP_DIF_ERR;
            comp->result = err;
            comp->bytes_completed = (uint32_t)off;
            free(blk);
            return;
        }

        dif_tag_t ntag;
        if (pass_guard) {
            ntag.guard_be = tag.guard_be;
        } else {
            uint16_t new_crc = qebui_dif_crc16(blk, blk_sz, crc_seed);
            if (inv_res) {
                new_crc = (uint16_t)(~new_crc);
            }
            ntag.guard_be = bswap16(new_crc);
        }
        uint16_t d_mask = (uint16_t)(~d->op.dif_upd.dest_app_tag_mask);
        ntag.app_tag_be = pass_app ? tag.app_tag_be : bswap16((uint16_t)(d_app & d_mask));
        ntag.ref_tag_be = pass_ref ? tag.ref_tag_be : bswap32(d_ref);
        memcpy(blk + blk_sz, &ntag, sizeof(ntag));

        if (host_write(dev, pasid, pasid_en, is_priv, d->dst_addr + off, blk, step) != 0) {
            set_fault(dev, comp, d->dst_addr + off, (uint32_t)off, true);
            free(blk);
            return;
        }
        off += step;
        s_ref += s_ref_inc;
        s_app = (uint16_t)(s_app + s_app_inc);
        d_ref += d_ref_inc;
        d_app = (uint16_t)(d_app + d_app_inc);
    }

    free(blk);
    comp->op.dif_upd.src_ref_tag = s_ref;
    comp->op.dif_upd.src_app_tag_mask = d->op.dif_upd.src_app_tag_mask;
    comp->op.dif_upd.src_app_tag = s_app;
    comp->op.dif_upd.dst_ref_tag = d_ref;
    comp->op.dif_upd.dst_app_tag_mask = d->op.dif_upd.dest_app_tag_mask;
    comp->op.dif_upd.dst_app_tag = d_app;
    comp->status = QEBUI_COMP_SUCCESS;
    dev->stats.bytes_transferred += size;
}

static void exec_cflush(qebui_dsa_device_t *dev, const qebui_dsa_hw_desc_t *d,
                        bool pasid_en, uint32_t pasid, bool is_priv,
                        qebui_dsa_comp_rec_t *comp)
{
    uint32_t size = d->xfer_size;
    if (size > 0) {
        uint64_t off = 0;
        while (off < size) {
            uint8_t byte = 0;
            uint64_t addr = d->dst_addr + off;
            if (host_read(dev, pasid, pasid_en, is_priv, addr, &byte, 1) != 0) {
                set_fault(dev, comp, addr, (uint32_t)off, true);
                return;
            }
            uint64_t next_page = (addr & ~0xFFFULL) + 0x1000ULL;
            off = next_page - d->dst_addr;
        }
    }
    comp->status = QEBUI_COMP_SUCCESS;
}

static void exec_batch(qebui_dsa_device_t *dev, uint32_t wq_idx,
                       const qebui_dsa_hw_desc_t *d,
                       bool pasid_en, uint32_t pasid, bool is_priv,
                       qebui_dsa_comp_rec_t *comp)
{
    uint32_t count = d->xfer_size; /* desc_count */
    uint32_t max_batch = 1u << dev->cfg.max_batch_shift;
    if (count < 2u || count > max_batch) {
        comp->status = QEBUI_COMP_DESC_CNT_ERANGE;
        return;
    }
    if ((d->src_addr & 0x3FULL) != 0) {
        comp->status = QEBUI_COMP_DESCLIST_ALIGN;
        return;
    }

    uint32_t failed = 0;
    for (uint32_t i = 0; i < count; i++) {
        qebui_dsa_hw_desc_t sub;
        uint64_t addr = d->src_addr + (uint64_t)i * sizeof(sub);
        if (host_read(dev, pasid, pasid_en, is_priv, addr, &sub, sizeof(sub)) != 0) {
            set_fault(dev, comp, addr, i, false);
            return;
        }
        uint8_t sub_status = QEBUI_COMP_NONE;
        qebui_dsa_execute_desc(dev, wq_idx, &sub, pasid_en, pasid, is_priv,
                               true, (uint16_t)i, &sub_status);
        if (sub_status != QEBUI_COMP_SUCCESS && sub_status != QEBUI_COMP_SUCCESS_PRED) {
            failed++;
        }
    }

    comp->bytes_completed = count;
    comp->status = (failed == 0) ? QEBUI_COMP_SUCCESS : QEBUI_COMP_BATCH_FAIL;
}

/* ---------------- Top-level execution dispatcher ---------------- */

int qebui_dsa_execute_desc(qebui_dsa_device_t *dev, uint32_t wq_idx,
                           const qebui_dsa_hw_desc_t *desc,
                           bool pasid_en, uint32_t pasid, bool is_priv,
                           bool in_batch, uint16_t batch_idx,
                           uint8_t *out_status)
{
    uint8_t opcode = (uint8_t)QEBUI_DESC_OPCODE(desc);
    qebui_dsa_comp_rec_t comp;
    memset(&comp, 0, sizeof(comp));

    dev->stats.descriptors_submitted++;

    if (in_batch && opcode == QEBUI_DSA_OP_BATCH) {
        comp.status = QEBUI_COMP_BAD_OPCODE;
        qebui_dsa_record_swerr(dev, wq_idx, desc, QEBUI_COMP_BAD_OPCODE, 0, false, batch_idx, true);
        goto finish;
    }

    if (!qebui_dsa_op_supported(dev, wq_idx, opcode)) {
        comp.status = QEBUI_COMP_BAD_OPCODE;
        qebui_dsa_record_swerr(dev, wq_idx, desc, QEBUI_COMP_BAD_OPCODE, 0, false, batch_idx, in_batch);
        goto finish;
    }

    /* Validate transfer size for data movement opcodes */
    uint32_t max_xfer = 1u << dev->cfg.max_xfer_shift;
    switch (opcode) {
    case QEBUI_DSA_OP_NOOP:
    case QEBUI_DSA_OP_DRAIN:
        if (QEBUI_DESC_FLAGS(desc) & QEBUI_OP_FLAG_BOF) {
            comp.status = QEBUI_COMP_INVALID_FLAGS;
        } else {
            comp.status = QEBUI_COMP_SUCCESS;
        }
        break;

    case QEBUI_DSA_OP_CFLUSH:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_cflush(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_BATCH:
        if (QEBUI_DESC_FLAGS(desc) & QEBUI_OP_FLAG_BOF) {
            comp.status = QEBUI_COMP_INVALID_FLAGS;
        } else {
            exec_batch(dev, wq_idx, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_MEMMOVE:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_memmove(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_MEMFILL:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_memfill(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_COMPARE:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_compare(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_COMPVAL:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_compval(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_CR_DELTA:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_cr_delta(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_AP_DELTA:
        exec_ap_delta(dev, desc, pasid_en, pasid, is_priv, &comp);
        break;

    case QEBUI_DSA_OP_DUALCAST:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_dualcast(dev, desc, pasid_en, pasid, is_priv, &comp);
        }
        break;

    case QEBUI_DSA_OP_CRCGEN:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_crc(dev, desc, pasid_en, pasid, is_priv, false, &comp);
        }
        break;

    case QEBUI_DSA_OP_COPY_CRC:
        if (desc->xfer_size > max_xfer) {
            comp.status = QEBUI_COMP_XFER_ERANGE;
        } else {
            exec_crc(dev, desc, pasid_en, pasid, is_priv, true, &comp);
        }
        break;

    case QEBUI_DSA_OP_DIF_CHECK:
        exec_dif_check(dev, desc, pasid_en, pasid, is_priv, false, &comp);
        break;

    case QEBUI_DSA_OP_DIF_INS:
        exec_dif_ins(dev, desc, pasid_en, pasid, is_priv, &comp);
        break;

    case QEBUI_DSA_OP_DIF_STRP:
        exec_dif_check(dev, desc, pasid_en, pasid, is_priv, true, &comp);
        break;

    case QEBUI_DSA_OP_DIF_UPDT:
        exec_dif_updt(dev, desc, pasid_en, pasid, is_priv, &comp);
        break;

    default:
        comp.status = QEBUI_COMP_BAD_OPCODE;
        qebui_dsa_record_swerr(dev, wq_idx, desc, QEBUI_COMP_BAD_OPCODE, 0, false, batch_idx, in_batch);
        break;
    }

finish:
    if (comp.status == QEBUI_COMP_SUCCESS || comp.status == QEBUI_COMP_SUCCESS_PRED) {
        dev->stats.descriptors_completed++;
    } else {
        dev->stats.descriptors_failed++;
    }

    write_comp(dev, wq_idx, desc, pasid_en, pasid, is_priv, &comp);
    if (!in_batch) {
        raise_comp_irq(dev, wq_idx, desc);
    }

    if (out_status) {
        *out_status = comp.status;
    }
    return 0;
}
