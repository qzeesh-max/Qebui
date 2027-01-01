/*
 * Qebui - QEMU Intel DSA ENQCMD/MOVDIR64B Portal Dispatch Interface
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef HW_MISC_INTEL_DSA_PORTAL_H
#define HW_MISC_INTEL_DSA_PORTAL_H

#include "exec/hwaddr.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct QebuiPortalOps {
    bool (*match)(void *opaque, hwaddr gpa);
    int  (*submit)(void *opaque, hwaddr gpa, const void *desc64,
                   uint32_t pasid, bool pasid_valid, bool is_supervisor,
                   bool is_enqcmd);
} QebuiPortalOps;

void qebui_portal_register(const QebuiPortalOps *ops, void *opaque);
void qebui_portal_unregister(void *opaque);

/*
 * Attempt to submit a 64-byte descriptor to a registered DSA portal.
 * Returns:
 *   0  = accepted by DSA portal (ENQCMD ZF = 0)
 *   1  = rejected / busy / retry (ENQCMD ZF = 1)
 *  -1  = gpa is not a registered DSA portal
 */
int qebui_portal_submit(hwaddr gpa, const void *desc64,
                        uint32_t pasid, bool pasid_valid,
                        bool is_supervisor, bool is_enqcmd);

#endif /* HW_MISC_INTEL_DSA_PORTAL_H */
