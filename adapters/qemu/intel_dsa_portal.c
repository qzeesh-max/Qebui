/*
 * Qebui - QEMU Intel DSA Portal Registry
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qemu/osdep.h"
#include "hw/misc/intel_dsa_portal.h"

#define MAX_DSA_PORTALS 16

typedef struct PortalEntry {
    const QebuiPortalOps *ops;
    void *opaque;
} PortalEntry;

static PortalEntry g_portals[MAX_DSA_PORTALS];
static int g_num_portals = 0;

void qebui_portal_register(const QebuiPortalOps *ops, void *opaque)
{
    if (!ops || g_num_portals >= MAX_DSA_PORTALS) {
        return;
    }
    g_portals[g_num_portals].ops = ops;
    g_portals[g_num_portals].opaque = opaque;
    g_num_portals++;
}

void qebui_portal_unregister(void *opaque)
{
    for (int i = 0; i < g_num_portals; i++) {
        if (g_portals[i].opaque == opaque) {
            g_portals[i] = g_portals[g_num_portals - 1];
            g_num_portals--;
            return;
        }
    }
}

int qebui_portal_submit(hwaddr gpa, const void *desc64,
                        uint32_t pasid, bool pasid_valid,
                        bool is_supervisor, bool is_enqcmd)
{
    for (int i = 0; i < g_num_portals; i++) {
        if (g_portals[i].ops->match(g_portals[i].opaque, gpa)) {
            return g_portals[i].ops->submit(g_portals[i].opaque, gpa, desc64,
                                            pasid, pasid_valid, is_supervisor,
                                            is_enqcmd);
        }
    }
    return -1;
}
