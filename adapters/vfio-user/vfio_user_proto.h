/*
 * Qebui - vfio-user v0 Protocol Definitions
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef QEBUI_VFIO_USER_PROTO_H
#define QEBUI_VFIO_USER_PROTO_H

#include <stdint.h>

#define VFIO_USER_F_TYPE_COMMAND   0u
#define VFIO_USER_F_TYPE_REPLY     1u
#define VFIO_USER_F_NO_REPLY       (1u << 4)
#define VFIO_USER_F_ERROR          (1u << 5)

#define VFIO_USER_MAJOR_VER        0u
#define VFIO_USER_MINOR_VER        1u

enum vfio_user_command {
    VFIO_USER_VERSION                  = 1,
    VFIO_USER_DMA_MAP                  = 2,
    VFIO_USER_DMA_UNMAP                = 3,
    VFIO_USER_DEVICE_GET_INFO          = 4,
    VFIO_USER_DEVICE_GET_REGION_INFO   = 5,
    VFIO_USER_DEVICE_GET_REGION_IO_FDS = 6,
    VFIO_USER_DEVICE_GET_IRQ_INFO      = 7,
    VFIO_USER_DEVICE_SET_IRQS          = 8,
    VFIO_USER_REGION_READ              = 9,
    VFIO_USER_REGION_WRITE             = 10,
    VFIO_USER_DMA_READ                 = 11,
    VFIO_USER_DMA_WRITE                = 12,
    VFIO_USER_DEVICE_RESET             = 13,
    VFIO_USER_DIRTY_PAGES              = 14,
};

typedef struct __attribute__((packed)) vfio_user_header {
    uint16_t msg_id;
    uint16_t cmd;
    uint32_t msg_size;
    uint32_t flags;
    uint32_t error_no;
} vfio_user_header_t;

typedef struct __attribute__((packed)) vfio_user_version {
    uint16_t major;
    uint16_t minor;
    /* optional JSON capabilities follow */
} vfio_user_version_t;

#define VFIO_USER_F_DMA_REGION_READ  (1u << 0)
#define VFIO_USER_F_DMA_REGION_WRITE (1u << 1)

typedef struct __attribute__((packed)) vfio_user_dma_region {
    uint64_t addr;
    uint64_t size;
    uint64_t offset;
    uint32_t prot;
    uint32_t flags;
} vfio_user_dma_region_t;

typedef struct __attribute__((packed)) vfio_user_dma_region_access {
    uint64_t addr;
    uint32_t count;
    /* data follows for write / reply to read */
} vfio_user_dma_region_access_t;

#define VFIO_DEVICE_FLAGS_RESET (1u << 0)
#define VFIO_DEVICE_FLAGS_PCI   (1u << 1)

typedef struct __attribute__((packed)) vfio_user_device_info {
    uint32_t argsz;
    uint32_t flags;
    uint32_t num_regions;
    uint32_t num_irqs;
} vfio_user_device_info_t;

#define VFIO_REGION_INFO_FLAG_READ  (1u << 0)
#define VFIO_REGION_INFO_FLAG_WRITE (1u << 1)
#define VFIO_REGION_INFO_FLAG_MMAP  (1u << 2)
#define VFIO_REGION_INFO_FLAG_CAPS  (1u << 3)

typedef struct __attribute__((packed)) vfio_user_region_info {
    uint32_t argsz;
    uint32_t flags;
    uint32_t index;
    uint32_t cap_offset;
    uint64_t size;
    uint64_t offset;
} vfio_user_region_info_t;

typedef struct __attribute__((packed)) vfio_user_region_access {
    uint64_t offset;
    uint32_t region;
    uint32_t count;
    /* data follows */
} vfio_user_region_access_t;

#define VFIO_IRQ_INFO_EVENTFD (1u << 0)
#define VFIO_IRQ_INFO_MASKABLE (1u << 1)

typedef struct __attribute__((packed)) vfio_user_irq_info {
    uint32_t argsz;
    uint32_t flags;
    uint32_t index;
    uint32_t count;
} vfio_user_irq_info_t;

#define VFIO_IRQ_SET_DATA_NONE    (1u << 0)
#define VFIO_IRQ_SET_DATA_EVENTFD (1u << 2)
#define VFIO_IRQ_SET_ACTION_TRIGGER (1u << 5)

typedef struct __attribute__((packed)) vfio_user_irq_set {
    uint32_t argsz;
    uint32_t flags;
    uint32_t index;
    uint32_t start;
    uint32_t count;
} vfio_user_irq_set_t;

/* Standard VFIO PCI region indices */
enum {
    VFU_PCI_BAR0_REGION_INDEX = 0,
    VFU_PCI_BAR1_REGION_INDEX = 1,
    VFU_PCI_BAR2_REGION_INDEX = 2,
    VFU_PCI_BAR3_REGION_INDEX = 3,
    VFU_PCI_BAR4_REGION_INDEX = 4,
    VFU_PCI_BAR5_REGION_INDEX = 5,
    VFU_PCI_ROM_REGION_INDEX  = 6,
    VFU_PCI_CONFIG_REGION_INDEX = 7,
    VFU_PCI_VGA_REGION_INDEX  = 8,
    VFU_PCI_NUM_REGIONS       = 9,
};

/* Standard VFIO PCI IRQ indices */
enum {
    VFU_PCI_INTX_IRQ_INDEX = 0,
    VFU_PCI_MSI_IRQ_INDEX  = 1,
    VFU_PCI_MSIX_IRQ_INDEX = 2,
    VFU_PCI_ERR_IRQ_INDEX  = 3,
    VFU_PCI_REQ_IRQ_INDEX  = 4,
    VFU_PCI_NUM_IRQS       = 5,
};

#endif /* QEBUI_VFIO_USER_PROTO_H */
