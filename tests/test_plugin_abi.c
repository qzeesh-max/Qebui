/*
 * Qebui - Dynamic C Plugin ABI (dlopen) Verification Test
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_plugin.h"

#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static uint8_t g_ram[65536];

static int p_read(void *o, uint32_t p, bool pe, bool pr, uint64_t a, void *b, size_t l)
{
    (void)o; (void)p; (void)pe; (void)pr;
    if (a + l > sizeof(g_ram)) return -EFAULT;
    memcpy(b, g_ram + a, l);
    return 0;
}

static int p_write(void *o, uint32_t p, bool pe, bool pr, uint64_t a, const void *b, size_t l)
{
    (void)o; (void)p; (void)pe; (void)pr;
    if (a + l > sizeof(g_ram)) return -EFAULT;
    memcpy(g_ram + a, b, l);
    return 0;
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    void *dl = dlopen(argv[1], RTLD_NOW);
    if (!dl) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", argv[1], dlerror());
        return 1;
    }

    qebui_dsa_get_plugin_v1_fn get_fn =
        (qebui_dsa_get_plugin_v1_fn)dlsym(dl, "qebui_dsa_get_plugin_v1");
    assert(get_fn != NULL);

    const qebui_dsa_plugin_v1_t *plug = get_fn();
    assert(plug != NULL);
    assert(plug->magic == QEBUI_DSA_PLUGIN_MAGIC);
    assert(plug->abi_version == QEBUI_DSA_PLUGIN_ABI_V1);

    qebui_dsa_config_t cfg;
    plug->default_config(&cfg);
    qebui_dsa_host_ops_t ops = { .dma_read = p_read, .dma_write = p_write };
    qebui_dsa_device_t *dev = plug->create(&cfg, &ops, NULL);
    assert(dev != NULL);

    plug->bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_DEVICE << 20), 4);
    plug->bar0_write(dev, QEBUI_WQCFG_OFFSET, 16, 4);
    plug->bar0_write(dev, QEBUI_REG_CMD, (QEBUI_CMD_ENABLE_WQ << 20) | 0, 4);

    memcpy(g_ram + 0x1000, "123456789", 9);
    qebui_dsa_hw_desc_t d;
    memset(&d, 0, sizeof(d));
    d.flags_opcode = ((uint32_t)QEBUI_DSA_OP_COPY_CRC << 24) | QEBUI_OP_FLAG_CRAV | QEBUI_OP_FLAG_RCR;
    d.completion_addr = 0x2000;
    d.src_addr = 0x1000;
    d.dst_addr = 0x3000;
    d.xfer_size = 9;

    assert(plug->bar2_enqcmd(dev, 0, &d, 7, true, false) == 0);
    const qebui_dsa_comp_rec_t *c = (const qebui_dsa_comp_rec_t *)(g_ram + 0x2000);
    assert(c->status == QEBUI_COMP_SUCCESS);
    assert((uint32_t)c->op.crc_val == 0xE3069283u);
    assert(memcmp(g_ram + 0x3000, "123456789", 9) == 0);

    printf("PASS: test_plugin_abi (%s %s)\n", plug->name, plug->version_str);
    plug->destroy(dev);
    dlclose(dl);
    return 0;
}
