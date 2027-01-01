/*
 * Qebui - vfio-user Server Integration Test (mock VMM client)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_spec.h"
#include "../adapters/vfio-user/vfio_user_proto.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static uint16_t g_mid = 1;

static int send_req(int fd, uint16_t cmd, const void *payload, size_t plen,
                    const int *fds, size_t nfds)
{
    vfio_user_header_t hdr = {
        .msg_id = g_mid++,
        .cmd = cmd,
        .msg_size = (uint32_t)(sizeof(hdr) + plen),
        .flags = VFIO_USER_F_TYPE_COMMAND,
        .error_no = 0,
    };
    struct iovec iov[2] = {
        { .iov_base = &hdr, .iov_len = sizeof(hdr) },
        { .iov_base = (void *)payload, .iov_len = plen },
    };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = iov;
    msg.msg_iovlen = plen ? 2 : 1;

    char cbuf[CMSG_SPACE(sizeof(int) * 4)];
    if (fds && nfds) {
        msg.msg_control = cbuf;
        msg.msg_controllen = CMSG_SPACE(nfds * sizeof(int));
        struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(nfds * sizeof(int));
        memcpy(CMSG_DATA(cm), fds, nfds * sizeof(int));
    }
    return sendmsg(fd, &msg, 0) > 0 ? 0 : -1;
}

static int recv_rep(int fd, void *out, size_t max_out)
{
    vfio_user_header_t hdr;
    ssize_t n = recv(fd, &hdr, sizeof(hdr), MSG_WAITALL);
    assert(n == (ssize_t)sizeof(hdr));
    assert((hdr.flags & VFIO_USER_F_TYPE_REPLY) != 0);
    assert((hdr.flags & VFIO_USER_F_ERROR) == 0);
    size_t plen = hdr.msg_size - sizeof(hdr);
    if (plen > 0) {
        assert(plen <= max_out);
        n = recv(fd, out, plen, MSG_WAITALL);
        assert(n == (ssize_t)plen);
    }
    return (int)plen;
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    const char *server_bin = argv[1];
    char sock_path[256];
    snprintf(sock_path, sizeof(sock_path), "qebui-vfu-%d.sock", (int)getpid());
    unlink(sock_path);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        execl(server_bin, server_bin, "--socket", sock_path, "--verbose", NULL);
        perror("execl");
        _exit(127);
    }

    /* Wait for server socket */
    int fd = -1;
    int last_err = 0;
    for (int i = 0; i < 50; i++) {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            break;
        }
        last_err = errno;
        close(fd);
        fd = -1;
        usleep(20000);
    }
    if (fd < 0) {
        fprintf(stderr, "connect(%s) failed: %s\n", sock_path, strerror(last_err));
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        return 1;
    }

    uint8_t buf[4096];

    /* 1. VERSION */
    vfio_user_version_t ver = { .major = VFIO_USER_MAJOR_VER, .minor = VFIO_USER_MINOR_VER };
    assert(send_req(fd, VFIO_USER_VERSION, &ver, sizeof(ver), NULL, 0) == 0);
    recv_rep(fd, buf, sizeof(buf));

    /* 2. PCI config read: verify Intel DSA 8086:0b25 */
    vfio_user_region_access_t ra = { .offset = 0, .region = VFU_PCI_CONFIG_REGION_INDEX, .count = 4 };
    assert(send_req(fd, VFIO_USER_REGION_READ, &ra, sizeof(ra), NULL, 0) == 0);
    recv_rep(fd, buf, sizeof(buf));
    uint32_t id = 0;
    memcpy(&id, buf + sizeof(ra), 4);
    assert((id & 0xFFFFu) == QEBUI_DSA_VENDOR_ID);
    assert(((id >> 16) & 0xFFFFu) == QEBUI_DSA_DEVICE_ID);

    /* 3. DMA_MAP a 64 KiB shared temp file at GPA 0x100000 */
    char mem_path[256];
    snprintf(mem_path, sizeof(mem_path), "qebui-ram-%d.bin", (int)getpid());
    int mfd = open(mem_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    assert(mfd >= 0);
    unlink(mem_path);
    assert(ftruncate(mfd, 65536) == 0);
    uint8_t *ram = (uint8_t *)mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    assert(ram != MAP_FAILED);

    vfio_user_dma_region_t dreg = {
        .addr = 0x100000, .size = 65536, .offset = 0,
        .prot = PROT_READ | PROT_WRITE,
        .flags = VFIO_USER_F_DMA_REGION_READ | VFIO_USER_F_DMA_REGION_WRITE,
    };
    assert(send_req(fd, VFIO_USER_DMA_MAP, &dreg, sizeof(dreg), &mfd, 1) == 0);
    recv_rep(fd, buf, sizeof(buf));

    /* 4. Enable device + WQ0 via BAR0 */
    uint32_t cmds[3][2] = {
        { QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_DEVICE << 20) },
        { QEBUI_WQCFG_OFFSET, 16u },
        { QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 0 },
    };
    for (int i = 0; i < 3; i++) {
        uint8_t wp[sizeof(ra) + 4];
        vfio_user_region_access_t wra = { .offset = cmds[i][0], .region = VFU_PCI_BAR0_REGION_INDEX, .count = 4 };
        memcpy(wp, &wra, sizeof(wra));
        memcpy(wp + sizeof(wra), &cmds[i][1], 4);
        assert(send_req(fd, VFIO_USER_REGION_WRITE, wp, sizeof(wp), NULL, 0) == 0);
        recv_rep(fd, buf, sizeof(buf));
    }

    /* 5. Submit MEMMOVE via BAR2 write */
    const char *msg = "Hello Intel DSA over vfio-user!";
    size_t mlen = strlen(msg) + 1;
    memcpy(ram + 0x1000, msg, mlen);

    qebui_dsa_hw_desc_t d;
    memset(&d, 0, sizeof(d));
    d.flags_opcode = ((uint32_t)QEBUI_DSA_OP_MEMMOVE << 24) | QEBUI_OP_FLAG_CRAV | QEBUI_OP_FLAG_RCR;
    d.completion_addr = 0x102000;
    d.src_addr = 0x101000;
    d.dst_addr = 0x103000;
    d.xfer_size = (uint32_t)mlen;

    uint8_t bp[sizeof(ra) + sizeof(d)];
    vfio_user_region_access_t bra = { .offset = 0, .region = VFU_PCI_BAR2_REGION_INDEX, .count = sizeof(d) };
    memcpy(bp, &bra, sizeof(bra));
    memcpy(bp + sizeof(bra), &d, sizeof(d));
    assert(send_req(fd, VFIO_USER_REGION_WRITE, bp, sizeof(bp), NULL, 0) == 0);
    recv_rep(fd, buf, sizeof(buf));

    const qebui_dsa_comp_rec_t *comp = (const qebui_dsa_comp_rec_t *)(ram + 0x2000);
    assert(comp->status == QEBUI_COMP_SUCCESS);
    assert(strcmp((const char *)(ram + 0x3000), msg) == 0);

    close(fd);
    int status = 0;
    waitpid(pid, &status, 0);
    munmap(ram, 65536);
    close(mfd);
    unlink(sock_path);
    printf("PASS: test_vfio_user\n");
    return 0;
}
