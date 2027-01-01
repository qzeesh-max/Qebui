/*
 * Qebui - Standalone vfio-user Server for Intel DSA
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Compatible with QEMU 10.1+ (-device vfio-user-pci,socket=...) and
 * Cloud Hypervisor (--device path=...) over UNIX domain sockets.
 */
#include "qebui/dsa_device.h"
#include "vfio_user_proto.h"

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/eventfd.h>
#endif

#define MAX_DMA_REGIONS 64
#define PCI_CFG_SIZE    4096

typedef struct dma_region {
    bool     used;
    uint64_t gpa;
    uint64_t size;
    uint8_t *hva;
    bool     mapped;
} dma_region_t;

typedef struct vfu_server {
    int                client_fd;
    qebui_dsa_device_t *dsa;
    uint8_t            pci_cfg[PCI_CFG_SIZE];
    dma_region_t       dma[MAX_DMA_REGIONS];
    int                msix_fds[QEBUI_DSA_MSIX_VECTORS];
    bool               verbose;
    uint16_t           next_msg_id;
} vfu_server_t;

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void init_pci_cfg(vfu_server_t *s, uint32_t version, uint32_t bar2_size)
{
    memset(s->pci_cfg, 0, sizeof(s->pci_cfg));

    /* Standard PCI header */
    uint16_t vid = QEBUI_DSA_VENDOR_ID;
    uint16_t did = QEBUI_DSA_DEVICE_ID;
    uint16_t status = 0x0010u; /* Capabilities list */
    uint8_t  rev = (version >= QEBUI_DSA_VER_2_0) ? QEBUI_DSA_REVISION_V2 : QEBUI_DSA_REVISION_V1;
    uint32_t cls = QEBUI_DSA_CLASS_CODE;

    memcpy(s->pci_cfg + 0x00, &vid, 2);
    memcpy(s->pci_cfg + 0x02, &did, 2);
    memcpy(s->pci_cfg + 0x06, &status, 2);
    s->pci_cfg[0x08] = rev;
    s->pci_cfg[0x09] = (uint8_t)(cls & 0xFFu);
    s->pci_cfg[0x0A] = (uint8_t)((cls >> 8) & 0xFFu);
    s->pci_cfg[0x0B] = (uint8_t)((cls >> 16) & 0xFFu);
    s->pci_cfg[0x0E] = 0x00; /* Type 0 header */

    /* BAR0: 64-bit MMIO, size 16 KiB */
    uint32_t bar0_flags = 0x00000004u;
    memcpy(s->pci_cfg + 0x10, &bar0_flags, 4);
    /* BAR2: 64-bit prefetchable MMIO (portals) */
    uint32_t bar2_flags = 0x0000000Cu;
    memcpy(s->pci_cfg + 0x18, &bar2_flags, 4);
    (void)bar2_size;

    uint16_t svid = QEBUI_DSA_SUBSYS_VENDOR_ID;
    uint16_t sdid = QEBUI_DSA_SUBSYS_DEVICE_ID;
    memcpy(s->pci_cfg + 0x2C, &svid, 2);
    memcpy(s->pci_cfg + 0x2E, &sdid, 2);

    /* Capabilities pointer -> 0x40 (PCIe) */
    s->pci_cfg[0x34] = 0x40;

    /* 0x40: PCIe Capability (Endpoint, v2) */
    s->pci_cfg[0x40] = 0x10;
    s->pci_cfg[0x41] = 0x80; /* next -> MSI-X at 0x80 */
    uint16_t pcie_cap = 0x0002u;
    memcpy(s->pci_cfg + 0x42, &pcie_cap, 2);

    /* 0x80: MSI-X Capability (9 vectors, Table @ BAR0+0x2000, PBA @ BAR0+0x3000) */
    s->pci_cfg[0x80] = 0x11;
    s->pci_cfg[0x81] = 0x00;
    uint16_t msix_ctrl = (uint16_t)(QEBUI_DSA_MSIX_VECTORS - 1u);
    uint32_t msix_tbl = QEBUI_MSIX_TABLE_OFFSET | 0u; /* BIR 0 */
    uint32_t msix_pba = QEBUI_MSIX_PBA_OFFSET | 0u;
    memcpy(s->pci_cfg + 0x82, &msix_ctrl, 2);
    memcpy(s->pci_cfg + 0x84, &msix_tbl, 4);
    memcpy(s->pci_cfg + 0x88, &msix_pba, 4);

    /* Extended capabilities: ATS (0x100) -> PRI (0x120) -> PASID (0x140) */
    uint32_t ats_hdr = 0x000Fu | (1u << 16) | (0x120u << 20);
    memcpy(s->pci_cfg + 0x100, &ats_hdr, 4);

    uint32_t pri_hdr = 0x0013u | (1u << 16) | (0x140u << 20);
    memcpy(s->pci_cfg + 0x120, &pri_hdr, 4);

    uint32_t pasid_hdr = 0x001Bu | (1u << 16) | (0u << 20);
    uint16_t pasid_cap = 0x0006u | (0x14u << 8); /* Exec+Priv, 20-bit PASID width */
    memcpy(s->pci_cfg + 0x140, &pasid_hdr, 4);
    memcpy(s->pci_cfg + 0x144, &pasid_cap, 2);
}

/* ---------------- Low-level UNIX socket helpers ---------------- */

static int send_msg(int fd, const vfio_user_header_t *hdr,
                    const void *payload, size_t payload_len,
                    const int *fds, size_t nfds)
{
    struct iovec iov[2];
    iov[0].iov_base = (void *)hdr;
    iov[0].iov_len = sizeof(*hdr);
    size_t niov = 1;
    if (payload && payload_len > 0) {
        iov[1].iov_base = (void *)payload;
        iov[1].iov_len = payload_len;
        niov = 2;
    }

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = iov;
    msg.msg_iovlen = niov;

    char cmsg_buf[CMSG_SPACE(sizeof(int) * 16)];
    if (fds && nfds > 0) {
        size_t bytes = nfds * sizeof(int);
        msg.msg_control = cmsg_buf;
        msg.msg_controllen = CMSG_SPACE(bytes);
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(bytes);
        memcpy(CMSG_DATA(cmsg), fds, bytes);
    }

    ssize_t n = sendmsg(fd, &msg, 0);
    return (n == (ssize_t)(sizeof(*hdr) + payload_len)) ? 0 : -1;
}

static int recv_exact(int fd, void *buf, size_t len, int *fds, size_t *nfds)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    size_t max_fds = nfds ? *nfds : 0;
    size_t got_fds = 0;

    while (got < len) {
        struct iovec iov;
        iov.iov_base = p + got;
        iov.iov_len = len - got;

        char cmsg_buf[CMSG_SPACE(sizeof(int) * 16)];
        memset(cmsg_buf, 0, sizeof(cmsg_buf));
        struct msghdr msg;
        memset(&msg, 0, sizeof(msg));
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);

        ssize_t n = recvmsg(fd, &msg, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return 0;
        }
        got += (size_t)n;

        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        while (cmsg) {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS &&
                cmsg->cmsg_len >= CMSG_LEN(sizeof(int))) {
                size_t cnt = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                const int *rfds = (const int *)CMSG_DATA(cmsg);
                for (size_t i = 0; i < cnt; i++) {
                    if (fds && got_fds < max_fds) {
                        fds[got_fds++] = rfds[i];
                    } else {
                        close(rfds[i]);
                    }
                }
            }
            cmsg = CMSG_NXTHDR(&msg, cmsg);
        }
    }
    if (nfds) {
        *nfds = got_fds;
    }
    return 1;
}

/* ---------------- Guest DMA callbacks ---------------- */

static uint8_t *find_dma_ptr(vfu_server_t *s, uint64_t addr, size_t len)
{
    for (int i = 0; i < MAX_DMA_REGIONS; i++) {
        if (!s->dma[i].used || !s->dma[i].mapped) {
            continue;
        }
        if (addr >= s->dma[i].gpa &&
            (addr - s->dma[i].gpa) <= s->dma[i].size &&
            len <= s->dma[i].size - (addr - s->dma[i].gpa)) {
            return s->dma[i].hva + (addr - s->dma[i].gpa);
        }
    }
    return NULL;
}

static int vfu_dma_read(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                        uint64_t addr, void *buf, size_t len)
{
    (void)pasid; (void)pasid_en; (void)priv;
    vfu_server_t *s = (vfu_server_t *)opaque;
    uint8_t *ptr = find_dma_ptr(s, addr, len);
    if (ptr) {
        memcpy(buf, ptr, len);
        return 0;
    }
    return -EFAULT;
}

static int vfu_dma_write(void *opaque, uint32_t pasid, bool pasid_en, bool priv,
                         uint64_t addr, const void *buf, size_t len)
{
    (void)pasid; (void)pasid_en; (void)priv;
    vfu_server_t *s = (vfu_server_t *)opaque;
    uint8_t *ptr = find_dma_ptr(s, addr, len);
    if (ptr) {
        memcpy(ptr, buf, len);
        return 0;
    }
    return -EFAULT;
}

static void vfu_trigger_msix(void *opaque, uint16_t vector)
{
    vfu_server_t *s = (vfu_server_t *)opaque;
    if (vector >= QEBUI_DSA_MSIX_VECTORS) {
        return;
    }
    int fd = s->msix_fds[vector];
    if (fd >= 0) {
        uint64_t one = 1;
        ssize_t ignored = write(fd, &one, sizeof(one));
        (void)ignored;
    }
}

static void vfu_log(void *opaque, int level, const char *fmt, ...)
{
    vfu_server_t *s = (vfu_server_t *)opaque;
    if (!s->verbose && level > QEBUI_LOG_WARN) {
        return;
    }
    fprintf(stderr, "[qebui-vfio-user] ");
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
}

/* ---------------- Protocol command handlers ---------------- */

static void send_reply(vfu_server_t *s, uint16_t msg_id, uint16_t cmd,
                       const void *payload, size_t len, uint32_t err)
{
    vfio_user_header_t rh;
    memset(&rh, 0, sizeof(rh));
    rh.msg_id = msg_id;
    rh.cmd = cmd;
    rh.msg_size = (uint32_t)(sizeof(rh) + len);
    rh.flags = VFIO_USER_F_TYPE_REPLY | (err ? VFIO_USER_F_ERROR : 0u);
    rh.error_no = err;
    (void)send_msg(s->client_fd, &rh, payload, len, NULL, 0);
}

static void handle_command(vfu_server_t *s, const vfio_user_header_t *hdr,
                           const uint8_t *payload, size_t plen,
                           const int *fds, size_t nfds)
{
    switch (hdr->cmd) {
    case VFIO_USER_VERSION: {
        vfio_user_version_t ver = {
            .major = VFIO_USER_MAJOR_VER,
            .minor = VFIO_USER_MINOR_VER,
        };
        send_reply(s, hdr->msg_id, hdr->cmd, &ver, sizeof(ver), 0);
        break;
    }

    case VFIO_USER_DMA_MAP: {
        if (plen < sizeof(vfio_user_dma_region_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_dma_region_t reg;
        memcpy(&reg, payload, sizeof(reg));
        int slot = -1;
        for (int i = 0; i < MAX_DMA_REGIONS; i++) {
            if (!s->dma[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            for (size_t i = 0; i < nfds; i++) close(fds[i]);
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, ENOSPC);
            break;
        }
        s->dma[slot].used = true;
        s->dma[slot].gpa = reg.addr;
        s->dma[slot].size = reg.size;
        s->dma[slot].mapped = false;
        if (nfds > 0) {
            void *m = mmap(NULL, (size_t)reg.size, PROT_READ | PROT_WRITE,
                           MAP_SHARED, fds[0], (off_t)reg.offset);
            if (m != MAP_FAILED) {
                s->dma[slot].hva = (uint8_t *)m;
                s->dma[slot].mapped = true;
            }
            for (size_t i = 0; i < nfds; i++) close(fds[i]);
        }
        send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, 0);
        break;
    }

    case VFIO_USER_DMA_UNMAP: {
        if (plen < sizeof(vfio_user_dma_region_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_dma_region_t reg;
        memcpy(&reg, payload, sizeof(reg));
        for (int i = 0; i < MAX_DMA_REGIONS; i++) {
            if (s->dma[i].used && s->dma[i].gpa == reg.addr) {
                if (s->dma[i].mapped) {
                    munmap(s->dma[i].hva, (size_t)s->dma[i].size);
                }
                memset(&s->dma[i], 0, sizeof(s->dma[i]));
                break;
            }
        }
        send_reply(s, hdr->msg_id, hdr->cmd, &reg, sizeof(reg), 0);
        break;
    }

    case VFIO_USER_DEVICE_GET_INFO: {
        vfio_user_device_info_t info = {
            .argsz = sizeof(info),
            .flags = VFIO_DEVICE_FLAGS_RESET | VFIO_DEVICE_FLAGS_PCI,
            .num_regions = VFU_PCI_NUM_REGIONS,
            .num_irqs = VFU_PCI_NUM_IRQS,
        };
        send_reply(s, hdr->msg_id, hdr->cmd, &info, sizeof(info), 0);
        break;
    }

    case VFIO_USER_DEVICE_GET_REGION_INFO: {
        if (plen < sizeof(vfio_user_region_info_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_region_info_t ri;
        memcpy(&ri, payload, sizeof(ri));
        uint32_t idx = ri.index;
        memset(&ri, 0, sizeof(ri));
        ri.argsz = sizeof(ri);
        ri.index = idx;
        if (idx == VFU_PCI_BAR0_REGION_INDEX) {
            ri.flags = VFIO_REGION_INFO_FLAG_READ | VFIO_REGION_INFO_FLAG_WRITE;
            ri.size = QEBUI_DSA_BAR0_SIZE;
        } else if (idx == VFU_PCI_BAR2_REGION_INDEX) {
            ri.flags = VFIO_REGION_INFO_FLAG_READ | VFIO_REGION_INFO_FLAG_WRITE;
            ri.size = qebui_dsa_get_bar2_size(s->dsa);
        } else if (idx == VFU_PCI_CONFIG_REGION_INDEX) {
            ri.flags = VFIO_REGION_INFO_FLAG_READ | VFIO_REGION_INFO_FLAG_WRITE;
            ri.size = PCI_CFG_SIZE;
        }
        send_reply(s, hdr->msg_id, hdr->cmd, &ri, sizeof(ri), 0);
        break;
    }

    case VFIO_USER_DEVICE_GET_IRQ_INFO: {
        if (plen < sizeof(vfio_user_irq_info_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_irq_info_t ii;
        memcpy(&ii, payload, sizeof(ii));
        if (ii.index == VFU_PCI_MSIX_IRQ_INDEX) {
            ii.flags = VFIO_IRQ_INFO_EVENTFD;
            ii.count = QEBUI_DSA_MSIX_VECTORS;
        } else {
            ii.flags = 0;
            ii.count = 0;
        }
        send_reply(s, hdr->msg_id, hdr->cmd, &ii, sizeof(ii), 0);
        break;
    }

    case VFIO_USER_DEVICE_SET_IRQS: {
        if (plen < sizeof(vfio_user_irq_set_t)) {
            for (size_t i = 0; i < nfds; i++) close(fds[i]);
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_irq_set_t iset;
        memcpy(&iset, payload, sizeof(iset));
        if (iset.index == VFU_PCI_MSIX_IRQ_INDEX &&
            (iset.flags & VFIO_IRQ_SET_ACTION_TRIGGER)) {
            if (iset.flags & VFIO_IRQ_SET_DATA_EVENTFD) {
                for (uint32_t i = 0; i < iset.count && i < nfds; i++) {
                    uint32_t vec = iset.start + i;
                    if (vec < QEBUI_DSA_MSIX_VECTORS) {
                        if (s->msix_fds[vec] >= 0) close(s->msix_fds[vec]);
                        s->msix_fds[vec] = fds[i];
                    } else {
                        close(fds[i]);
                    }
                }
            } else if (iset.flags & VFIO_IRQ_SET_DATA_NONE) {
                for (uint32_t i = 0; i < QEBUI_DSA_MSIX_VECTORS; i++) {
                    if (s->msix_fds[i] >= 0) {
                        close(s->msix_fds[i]);
                        s->msix_fds[i] = -1;
                    }
                }
            }
        }
        send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, 0);
        break;
    }

    case VFIO_USER_REGION_READ: {
        if (plen < sizeof(vfio_user_region_access_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_region_access_t ra;
        memcpy(&ra, payload, sizeof(ra));
        if (ra.count > 4096) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        uint8_t rbuf[sizeof(ra) + 4096];
        memcpy(rbuf, &ra, sizeof(ra));
        memset(rbuf + sizeof(ra), 0, ra.count);

        if (ra.region == VFU_PCI_CONFIG_REGION_INDEX && ra.offset + ra.count <= PCI_CFG_SIZE) {
            memcpy(rbuf + sizeof(ra), s->pci_cfg + ra.offset, ra.count);
        } else if (ra.region == VFU_PCI_BAR0_REGION_INDEX && (ra.count == 1 || ra.count == 2 || ra.count == 4 || ra.count == 8)) {
            uint64_t v = qebui_dsa_bar0_read(s->dsa, ra.offset, ra.count);
            memcpy(rbuf + sizeof(ra), &v, ra.count);
        }
        send_reply(s, hdr->msg_id, hdr->cmd, rbuf, sizeof(ra) + ra.count, 0);
        break;
    }

    case VFIO_USER_REGION_WRITE: {
        if (plen < sizeof(vfio_user_region_access_t)) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        vfio_user_region_access_t ra;
        memcpy(&ra, payload, sizeof(ra));
        const uint8_t *wdata = payload + sizeof(ra);
        if (plen < sizeof(ra) + ra.count) {
            send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, EINVAL);
            break;
        }
        if (ra.region == VFU_PCI_CONFIG_REGION_INDEX && ra.offset + ra.count <= PCI_CFG_SIZE) {
            memcpy(s->pci_cfg + ra.offset, wdata, ra.count);
        } else if (ra.region == VFU_PCI_BAR0_REGION_INDEX && (ra.count == 1 || ra.count == 2 || ra.count == 4 || ra.count == 8)) {
            uint64_t v = 0;
            memcpy(&v, wdata, ra.count);
            qebui_dsa_bar0_write(s->dsa, ra.offset, v, ra.count);
        } else if (ra.region == VFU_PCI_BAR2_REGION_INDEX) {
            qebui_dsa_bar2_write(s->dsa, ra.offset, wdata, ra.count);
        }
        send_reply(s, hdr->msg_id, hdr->cmd, &ra, sizeof(ra), 0);
        break;
    }

    case VFIO_USER_DEVICE_RESET:
        qebui_dsa_reset(s->dsa);
        send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, 0);
        break;

    default:
        send_reply(s, hdr->msg_id, hdr->cmd, NULL, 0, ENOTSUP);
        break;
    }
}

static void run_client(vfu_server_t *s, int cfd)
{
    s->client_fd = cfd;
    while (!g_stop) {
        vfio_user_header_t hdr;
        int fds[16];
        size_t nfds = 16;
        int r = recv_exact(cfd, &hdr, sizeof(hdr), fds, &nfds);
        if (r <= 0) {
            break;
        }
        if (hdr.msg_size < sizeof(hdr) || hdr.msg_size > (1024u * 1024u)) {
            break;
        }
        size_t plen = hdr.msg_size - sizeof(hdr);
        uint8_t *payload = NULL;
        if (plen > 0) {
            payload = (uint8_t *)malloc(plen);
            if (!payload) {
                break;
            }
            size_t extra_fds = 16 - nfds;
            r = recv_exact(cfd, payload, plen, fds + nfds, &extra_fds);
            nfds += extra_fds;
            if (r <= 0) {
                free(payload);
                break;
            }
        }
        handle_command(s, &hdr, payload, plen, fds, nfds);
        free(payload);
    }

    for (int i = 0; i < MAX_DMA_REGIONS; i++) {
        if (s->dma[i].used && s->dma[i].mapped) {
            munmap(s->dma[i].hva, (size_t)s->dma[i].size);
        }
        memset(&s->dma[i], 0, sizeof(s->dma[i]));
    }
    for (uint32_t i = 0; i < QEBUI_DSA_MSIX_VECTORS; i++) {
        if (s->msix_fds[i] >= 0) {
            close(s->msix_fds[i]);
            s->msix_fds[i] = -1;
        }
    }
    close(cfd);
    s->client_fd = -1;
}

int main(int argc, char **argv)
{
    const char *sock_path = NULL;
    qebui_dsa_config_t cfg;
    qebui_dsa_default_config(&cfg);
    bool verbose = false;

    static struct option opts[] = {
        { "socket",  required_argument, NULL, 's' },
        { "version", required_argument, NULL, 'v' },
        { "wqs",     required_argument, NULL, 'w' },
        { "groups",  required_argument, NULL, 'g' },
        { "engines", required_argument, NULL, 'e' },
        { "verbose", no_argument,       NULL, 'V' },
        { "help",    no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 }
    };

    int c;
    while ((c = getopt_long(argc, argv, "s:v:w:g:e:Vh", opts, NULL)) != -1) {
        switch (c) {
        case 's': sock_path = optarg; break;
        case 'v': cfg.version = (atoi(optarg) == 1) ? QEBUI_DSA_VER_1_0 : QEBUI_DSA_VER_2_0; break;
        case 'w': cfg.num_wqs = (uint32_t)atoi(optarg); break;
        case 'g': cfg.num_groups = (uint32_t)atoi(optarg); break;
        case 'e': cfg.num_engines = (uint32_t)atoi(optarg); break;
        case 'V': verbose = true; break;
        default:
            fprintf(stderr, "Usage: %s --socket /path/to.sock [--version 1|2] [--wqs N] [--groups N] [--engines N] [--verbose]\n", argv[0]);
            return (c == 'h') ? 0 : 1;
        }
    }

    if (!sock_path) {
        fprintf(stderr, "Error: --socket is required\n");
        return 1;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    vfu_server_t srv;
    memset(&srv, 0, sizeof(srv));
    srv.client_fd = -1;
    srv.verbose = verbose;
    for (uint32_t i = 0; i < QEBUI_DSA_MSIX_VECTORS; i++) {
        srv.msix_fds[i] = -1;
    }

    qebui_dsa_host_ops_t ops = {
        .dma_read     = vfu_dma_read,
        .dma_write    = vfu_dma_write,
        .trigger_msix = vfu_trigger_msix,
        .log          = vfu_log,
    };

    srv.dsa = qebui_dsa_create(&cfg, &ops, &srv);
    if (!srv.dsa) {
        fprintf(stderr, "Error: failed to create DSA device\n");
        return 1;
    }
    init_pci_cfg(&srv, cfg.version, qebui_dsa_get_bar2_size(srv.dsa));

    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (lfd < 0) {
        perror("socket");
        qebui_dsa_destroy(srv.dsa);
        return 1;
    }
    unlink(sock_path);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(lfd);
        qebui_dsa_destroy(srv.dsa);
        return 1;
    }
    if (listen(lfd, 1) < 0) {
        perror("listen");
        close(lfd);
        unlink(sock_path);
        qebui_dsa_destroy(srv.dsa);
        return 1;
    }

    if (verbose) {
        fprintf(stderr, "[qebui-vfio-user] Listening on %s (DSA v%x, %u WQs)\n",
                sock_path, qebui_dsa_get_version(srv.dsa), cfg.num_wqs);
    }

    int cfd = accept(lfd, NULL, NULL);
    if (cfd >= 0) {
        run_client(&srv, cfd);
    }

    close(lfd);
    unlink(sock_path);
    qebui_dsa_destroy(srv.dsa);
    return 0;
}
