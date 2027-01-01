/*
 * Qebui - Intel Data Streaming Accelerator (DSA) Emulation Library
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Architectural constants, register offsets, descriptors, and completion
 * records matching the Intel DSA 1.0/2.0 Architecture Specification.
 */
#ifndef QEBUI_DSA_SPEC_H
#define QEBUI_DSA_SPEC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* PCIe identification */
#define QEBUI_DSA_VENDOR_ID         0x8086u
#define QEBUI_DSA_DEVICE_ID         0x0b25u
#define QEBUI_DSA_CLASS_CODE        0x088000u /* Base 0x08 (System), Sub 0x80 (Other) */
#define QEBUI_DSA_SUBSYS_VENDOR_ID  0x8086u
#define QEBUI_DSA_SUBSYS_DEVICE_ID  0x0b25u
#define QEBUI_DSA_REVISION_V1       0x00u
#define QEBUI_DSA_REVISION_V2       0x01u

/* Hardware version register values */
#define QEBUI_DSA_VER_1_0           0x100u
#define QEBUI_DSA_VER_2_0           0x200u

/* PCI BAR layout */
#define QEBUI_DSA_MMIO_BAR          0
#define QEBUI_DSA_WQ_BAR            2
#define QEBUI_DSA_BAR0_SIZE         0x4000u /* 16 KiB */
#define QEBUI_DSA_PORTAL_PAGE_SIZE  0x1000u /* 4 KiB */
#define QEBUI_DSA_PORTALS_PER_WQ    4u      /* unlim, lim, + priv variants */
#define QEBUI_DSA_WQ_PORTAL_STRIDE  (QEBUI_DSA_PORTAL_PAGE_SIZE * QEBUI_DSA_PORTALS_PER_WQ) /* 0x4000 */

/* Limits */
#define QEBUI_DSA_MAX_WQS           8u
#define QEBUI_DSA_MAX_GROUPS        4u
#define QEBUI_DSA_MAX_ENGINES       8u
#define QEBUI_DSA_MSIX_VECTORS      (1u + QEBUI_DSA_MAX_WQS) /* vec 0 = misc/cmd, 1..8 = WQs */

/* BAR0 MMIO Register offsets */
#define QEBUI_REG_VER               0x000u
#define QEBUI_REG_GENCAP            0x010u
#define QEBUI_REG_WQCAP             0x020u
#define QEBUI_REG_GRPCAP            0x030u
#define QEBUI_REG_ENGCAP            0x038u
#define QEBUI_REG_OPCAP             0x040u /* 4 x uint64_t: 0x40..0x5F */
#define QEBUI_REG_TABLE_OFFSET      0x060u /* 2 x uint64_t: 0x60..0x6F */
#define QEBUI_REG_GENCFG            0x080u
#define QEBUI_REG_GENCTRL           0x088u
#define QEBUI_REG_GENSTS            0x090u
#define QEBUI_REG_INTCAUSE          0x098u
#define QEBUI_REG_CMD               0x0A0u
#define QEBUI_REG_CMDSTS            0x0A8u
#define QEBUI_REG_CMDCAP            0x0B0u
#define QEBUI_REG_SWERR             0x0C0u /* 4 x uint64_t: 0xC0..0xDF */
#define QEBUI_REG_EVLCFG            0x0E0u /* 2 x uint64_t: 0xE0..0xEF */
#define QEBUI_REG_EVLSTATUS         0x0F0u /* uint64_t: 0xF0..0xF7 */

/* Table offsets inside BAR0 (must be multiples of 0x100) */
#define QEBUI_TABLE_MULT            0x100u
#define QEBUI_WQCFG_OFFSET          0x0400u /* 8 WQs x 64 B = 0x200 (0x0400..0x05FF) */
#define QEBUI_GRPCFG_OFFSET         0x0800u /* 4 groups x 64 B = 0x100 (0x0800..0x08FF) */
#define QEBUI_MSIX_PERM_OFFSET      0x0C00u /* 9 entries x 8 B = 0x48 (0x0C00..0x0C47) */
#define QEBUI_MSIX_TABLE_OFFSET     0x2000u /* MSI-X table (9 x 16 B = 0x90) */
#define QEBUI_MSIX_PBA_OFFSET       0x3000u /* MSI-X PBA */

#define QEBUI_WQCFG_STRIDE          64u
#define QEBUI_GRPCFG_STRIDE         64u
#define QEBUI_MSIX_PERM_STRIDE      8u

/* GENSTS states */
#define QEBUI_DEV_STATE_DISABLED    0u
#define QEBUI_DEV_STATE_ENABLED     1u
#define QEBUI_DEV_STATE_DRAIN       2u
#define QEBUI_DEV_STATE_HALT        3u

/* INTCAUSE bits */
#define QEBUI_INTC_ERR              (1u << 0)
#define QEBUI_INTC_CMD              (1u << 1)
#define QEBUI_INTC_OCCUPY           (1u << 2)
#define QEBUI_INTC_PERFMON_OVFL     (1u << 3)
#define QEBUI_INTC_HALT_STATE       (1u << 4)
#define QEBUI_INTC_EVL              (1u << 5)
#define QEBUI_INTC_HANDLE_REVOKED   (1u << 31)

/* GENCTRL bits */
#define QEBUI_GENCTRL_SOFTERR_INT   (1u << 0)
#define QEBUI_GENCTRL_HALT_INT      (1u << 1)
#define QEBUI_GENCTRL_EVL_INT       (1u << 2)

/* SWERR bits */
#define QEBUI_SWERR_VALID           (1ULL << 0)
#define QEBUI_SWERR_OVERFLOW        (1ULL << 1)
#define QEBUI_SWERR_DESC_VALID      (1ULL << 2)
#define QEBUI_SWERR_WQ_IDX_VALID    (1ULL << 3)
#define QEBUI_SWERR_BATCH           (1ULL << 4)
#define QEBUI_SWERR_FAULT_RW        (1ULL << 5)
#define QEBUI_SWERR_PRIV            (1ULL << 6)
#define QEBUI_SWERR_ACK             (QEBUI_SWERR_VALID | QEBUI_SWERR_OVERFLOW)

/* Commands (IDXD_CMD_*) */
enum qebui_idxd_cmd {
    QEBUI_CMD_ENABLE_DEVICE      = 1,
    QEBUI_CMD_DISABLE_DEVICE     = 2,
    QEBUI_CMD_DRAIN_ALL          = 3,
    QEBUI_CMD_ABORT_ALL          = 4,
    QEBUI_CMD_RESET_DEVICE       = 5,
    QEBUI_CMD_ENABLE_WQ          = 6,
    QEBUI_CMD_DISABLE_WQ         = 7,
    QEBUI_CMD_DRAIN_WQ           = 8,
    QEBUI_CMD_ABORT_WQ           = 9,
    QEBUI_CMD_RESET_WQ           = 10,
    QEBUI_CMD_DRAIN_PASID        = 11,
    QEBUI_CMD_ABORT_PASID        = 12,
    QEBUI_CMD_REQUEST_INT_HANDLE = 13,
    QEBUI_CMD_RELEASE_INT_HANDLE = 14,
};

#define QEBUI_CMD_INT_HANDLE_IMS     0x10000u
#define QEBUI_CMDSTS_ACTIVE          (1u << 31)
#define QEBUI_CMDSTS_RES_SHIFT       8u

/* CMDSTS error codes */
enum qebui_idxd_cmdsts_err {
    QEBUI_CMDSTS_SUCCESS             = 0x00,
    QEBUI_CMDSTS_INVAL_CMD           = 0x01,
    QEBUI_CMDSTS_INVAL_WQIDX         = 0x02,
    QEBUI_CMDSTS_HW_ERR              = 0x03,
    QEBUI_CMDSTS_ERR_DEV_ENABLED     = 0x10,
    QEBUI_CMDSTS_ERR_CONFIG          = 0x11,
    QEBUI_CMDSTS_ERR_BUSMASTER_EN    = 0x12,
    QEBUI_CMDSTS_ERR_PASID_INVAL     = 0x13,
    QEBUI_CMDSTS_ERR_WQ_SIZE_ERANGE  = 0x14,
    QEBUI_CMDSTS_ERR_GRP_CONFIG      = 0x15,
    QEBUI_CMDSTS_ERR_DEV_NOTEN       = 0x20,
    QEBUI_CMDSTS_ERR_WQ_ENABLED      = 0x21,
    QEBUI_CMDSTS_ERR_WQ_SIZE         = 0x22,
    QEBUI_CMDSTS_ERR_WQ_PRIOR        = 0x23,
    QEBUI_CMDSTS_ERR_WQ_MODE         = 0x24,
    QEBUI_CMDSTS_ERR_BOF_EN          = 0x25,
    QEBUI_CMDSTS_ERR_PASID_EN        = 0x26,
    QEBUI_CMDSTS_ERR_MAX_BATCH_SIZE  = 0x27,
    QEBUI_CMDSTS_ERR_MAX_XFER_SIZE   = 0x28,
    QEBUI_CMDSTS_ERR_DIS_DEV_EN      = 0x31,
    QEBUI_CMDSTS_ERR_DEV_NOT_EN      = 0x32,
    QEBUI_CMDSTS_ERR_INVAL_INT_IDX   = 0x41,
    QEBUI_CMDSTS_ERR_NO_HANDLE       = 0x42,
};

/* Descriptor flags (bits [23:0] of dword 1) */
#define QEBUI_OP_FLAG_FENCE          (1u << 0)
#define QEBUI_OP_FLAG_BOF            (1u << 1)
#define QEBUI_OP_FLAG_CRAV           (1u << 2)
#define QEBUI_OP_FLAG_RCR            (1u << 3)
#define QEBUI_OP_FLAG_RCI            (1u << 4)
#define QEBUI_OP_FLAG_CRSTS          (1u << 5)
#define QEBUI_OP_FLAG_CR             (1u << 7)   /* Check result (Compare/Compval) */
#define QEBUI_OP_FLAG_CC             (1u << 8)   /* Cache control */
#define QEBUI_OP_FLAG_ADDR1_TCS      (1u << 9)
#define QEBUI_OP_FLAG_ADDR2_TCS      (1u << 10)
#define QEBUI_OP_FLAG_ADDR3_TCS      (1u << 11)
#define QEBUI_OP_FLAG_CR_TCS         (1u << 12)
#define QEBUI_OP_FLAG_STORD          (1u << 13)
#define QEBUI_OP_FLAG_DRDBK          (1u << 14)
#define QEBUI_OP_FLAG_DSTS           (1u << 15)

/* CRC-specific flags (bits [23:16]) */
#define QEBUI_CRC_FLAG_READ_SEED     (1u << 16)
#define QEBUI_CRC_FLAG_BYPASS_INVREF (1u << 17)
#define QEBUI_CRC_FLAG_BYPASS_DATREF (1u << 18)

/* DSA opcodes */
enum qebui_dsa_opcode {
    QEBUI_DSA_OP_NOOP       = 0x00,
    QEBUI_DSA_OP_BATCH      = 0x01,
    QEBUI_DSA_OP_DRAIN      = 0x02,
    QEBUI_DSA_OP_MEMMOVE    = 0x03,
    QEBUI_DSA_OP_MEMFILL    = 0x04,
    QEBUI_DSA_OP_COMPARE    = 0x05,
    QEBUI_DSA_OP_COMPVAL    = 0x06,
    QEBUI_DSA_OP_CR_DELTA   = 0x07,
    QEBUI_DSA_OP_AP_DELTA   = 0x08,
    QEBUI_DSA_OP_DUALCAST   = 0x09,
    QEBUI_DSA_OP_CRCGEN     = 0x10,
    QEBUI_DSA_OP_COPY_CRC   = 0x11,
    QEBUI_DSA_OP_DIF_CHECK  = 0x12,
    QEBUI_DSA_OP_DIF_INS    = 0x13,
    QEBUI_DSA_OP_DIF_STRP   = 0x14,
    QEBUI_DSA_OP_DIF_UPDT   = 0x15,
    QEBUI_DSA_OP_CFLUSH     = 0x20,
};

/* DSA completion record status codes */
enum qebui_dsa_comp_status {
    QEBUI_COMP_NONE              = 0x00,
    QEBUI_COMP_SUCCESS           = 0x01,
    QEBUI_COMP_SUCCESS_PRED      = 0x02,
    QEBUI_COMP_PAGE_FAULT_NOBOF  = 0x03,
    QEBUI_COMP_PAGE_FAULT_IR     = 0x04,
    QEBUI_COMP_BATCH_FAIL        = 0x05,
    QEBUI_COMP_BATCH_PAGE_FAULT  = 0x06,
    QEBUI_COMP_DR_OFFSET_NOINC   = 0x07,
    QEBUI_COMP_DR_OFFSET_ERANGE  = 0x08,
    QEBUI_COMP_DIF_ERR           = 0x09,
    QEBUI_COMP_BAD_OPCODE        = 0x10,
    QEBUI_COMP_INVALID_FLAGS     = 0x11,
    QEBUI_COMP_NOZERO_RESERVE    = 0x12,
    QEBUI_COMP_XFER_ERANGE       = 0x13,
    QEBUI_COMP_DESC_CNT_ERANGE   = 0x14,
    QEBUI_COMP_DR_ERANGE         = 0x15,
    QEBUI_COMP_OVERLAP_BUFFERS   = 0x16,
    QEBUI_COMP_DCAST_ERR         = 0x17,
    QEBUI_COMP_DESCLIST_ALIGN    = 0x18,
    QEBUI_COMP_INT_HANDLE_INVAL  = 0x19,
    QEBUI_COMP_CRA_XLAT          = 0x1a,
    QEBUI_COMP_CRA_ALIGN         = 0x1b,
    QEBUI_COMP_ADDR_ALIGN        = 0x1c,
    QEBUI_COMP_PRIV_BAD          = 0x1d,
    QEBUI_COMP_TRAFFIC_CLASS_CONF = 0x1e,
    QEBUI_COMP_PFAULT_RDBA       = 0x1f,
    QEBUI_COMP_HW_ERR1           = 0x20,
    QEBUI_COMP_HW_ERR_DRB        = 0x21,
    QEBUI_COMP_TRANSLATION_FAIL  = 0x22,
};

#define QEBUI_COMP_STATUS_WRITE      0x80u

/* DIF operation-specific flags byte (byte 42: dif_chk_flags / dif_ins_flags / dif_upd_flags) */
#define QEBUI_DIF_BLK_SIZE_MASK      0x03u
#define QEBUI_DIF_FLAG_INV_CRC_SEED  (1u << 2)
#define QEBUI_DIF_FLAG_INV_CRC_RES   (1u << 3)

/* DIF source flags byte (byte 40: src_dif_flags / src_upd_flags) */
#define QEBUI_DIF_SRC_F_DETECT_ERR   (1u << 0)
#define QEBUI_DIF_SRC_F_DETECT_ALL   (1u << 1)
#define QEBUI_DIF_SRC_F_DETECT_APP   (1u << 2)
#define QEBUI_DIF_SRC_F_DETECT_TAGS  (1u << 3)
#define QEBUI_DIF_SRC_INC_APP        (1u << 4)
#define QEBUI_DIF_SRC_GUARD_DIS      (1u << 5)
#define QEBUI_DIF_SRC_REF_DIS        (1u << 6)
#define QEBUI_DIF_SRC_FIX_REF        (1u << 7)

/* DIF destination flags byte (byte 41: dest_dif_flags / upd_dest_flags) */
#define QEBUI_DIF_DST_APP_PASS       (1u << 3)
#define QEBUI_DIF_DST_INC_APP        (1u << 4)
#define QEBUI_DIF_DST_GUARD_PASS     (1u << 5)
#define QEBUI_DIF_DST_REF_PASS       (1u << 6)
#define QEBUI_DIF_DST_FIX_REF        (1u << 7)

/* DIF error bits in completion record dif_status */
#define QEBUI_DIF_ERR_GUARD          0x01u
#define QEBUI_DIF_ERR_APP_TAG        0x02u
#define QEBUI_DIF_ERR_REF_TAG        0x04u
#define QEBUI_DIF_ERR_ALL_F          0x08u

/* 64-byte hardware descriptor */
typedef struct __attribute__((packed)) qebui_dsa_hw_desc {
    uint32_t pasid_rsvd_priv;    /* [19:0] pasid, [30:20] rsvd, [31] priv */
    uint32_t flags_opcode;       /* [23:0] flags, [31:24] opcode */
    uint64_t completion_addr;
    uint64_t src_addr;           /* also rdback_addr, pattern, desc_list_addr */
    uint64_t dst_addr;           /* also rdback_addr2, src2_addr, comp_pattern */
    uint32_t xfer_size;          /* also desc_count, region_size */
    uint16_t int_handle;
    uint16_t rsvd1;
    union {
        uint8_t expected_res;
        struct __attribute__((packed)) {
            uint64_t delta_addr;
            uint32_t max_delta_size;
            uint32_t delta_rsvd;
            uint8_t  expected_res_mask;
        } delta;
        uint32_t delta_rec_size;
        uint64_t dest2;
        struct __attribute__((packed)) {
            uint32_t crc_seed;
            uint32_t crc_rsvd;
            uint64_t seed_addr;
        } crc;
        struct __attribute__((packed)) {
            uint8_t  src_dif_flags;
            uint8_t  dif_chk_res;
            uint8_t  dif_chk_flags;
            uint8_t  dif_chk_res2[5];
            uint32_t chk_ref_tag_seed;
            uint16_t chk_app_tag_mask;
            uint16_t chk_app_tag_seed;
        } dif_chk;
        struct __attribute__((packed)) {
            uint8_t  dif_ins_res;
            uint8_t  dest_dif_flags;
            uint8_t  dif_ins_flags;
            uint8_t  dif_ins_res2[13];
            uint32_t ins_ref_tag_seed;
            uint16_t ins_app_tag_mask;
            uint16_t ins_app_tag_seed;
        } dif_ins;
        struct __attribute__((packed)) {
            uint8_t  src_upd_flags;
            uint8_t  upd_dest_flags;
            uint8_t  dif_upd_flags;
            uint8_t  dif_upd_res[5];
            uint32_t src_ref_tag_seed;
            uint16_t src_app_tag_mask;
            uint16_t src_app_tag_seed;
            uint32_t dest_ref_tag_seed;
            uint16_t dest_app_tag_mask;
            uint16_t dest_app_tag_seed;
        } dif_upd;
        uint64_t pattern_upper;
        uint8_t  op_specific[24];
    } op;
} qebui_dsa_hw_desc_t;

/* 32-byte completion record */
typedef struct __attribute__((packed)) qebui_dsa_comp_rec {
    uint8_t  status;
    uint8_t  result;             /* also dif_status */
    uint8_t  fault_info;
    uint8_t  rsvd;
    uint32_t bytes_completed;    /* also descs_completed */
    uint64_t fault_addr;
    union {
        uint32_t invalid_flags;
        uint32_t delta_rec_size;
        uint64_t crc_val;
        struct __attribute__((packed)) {
            uint32_t ref_tag;
            uint16_t app_tag_mask;
            uint16_t app_tag;
        } dif_chk;
        struct __attribute__((packed)) {
            uint64_t res;
            uint32_t ref_tag;
            uint16_t app_tag_mask;
            uint16_t app_tag;
        } dif_ins;
        struct __attribute__((packed)) {
            uint32_t src_ref_tag;
            uint16_t src_app_tag_mask;
            uint16_t src_app_tag;
            uint32_t dst_ref_tag;
            uint16_t dst_app_tag_mask;
            uint16_t dst_app_tag;
        } dif_upd;
        uint8_t op_specific[16];
    } op;
} qebui_dsa_comp_rec_t;

/* Helper macros for descriptor word 0/1 */
#define QEBUI_DESC_PASID(d)      ((d)->pasid_rsvd_priv & 0xFFFFFu)
#define QEBUI_DESC_PRIV(d)       (((d)->pasid_rsvd_priv >> 31) & 1u)
#define QEBUI_DESC_FLAGS(d)      ((d)->flags_opcode & 0xFFFFFFu)
#define QEBUI_DESC_OPCODE(d)     (((d)->flags_opcode >> 24) & 0xFFu)

/* Work queue modes */
#define QEBUI_WQ_MODE_SHARED     0u
#define QEBUI_WQ_MODE_DEDICATED  1u

/* Work queue states */
#define QEBUI_WQ_STATE_DISABLED  0u
#define QEBUI_WQ_STATE_ENABLED   1u

/* Delta record format (10 bytes: 16-bit offset in 8B units + 64-bit value) */
typedef struct __attribute__((packed)) qebui_delta_record {
    uint16_t offset;
    uint64_t data;
} qebui_delta_record_t;

#ifdef __cplusplus
}
#endif

/* Compile-time size verification */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(qebui_dsa_hw_desc_t) == 64, "qebui_dsa_hw_desc_t must be 64 bytes");
_Static_assert(sizeof(qebui_dsa_comp_rec_t) == 32, "qebui_dsa_comp_rec_t must be 32 bytes");
_Static_assert(sizeof(qebui_delta_record_t) == 10, "qebui_delta_record_t must be 10 bytes");
#endif

#endif /* QEBUI_DSA_SPEC_H */
