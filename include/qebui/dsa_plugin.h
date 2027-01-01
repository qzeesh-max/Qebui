/*
 * Qebui - Versioned Dynamic C Plugin ABI (dlopen-compatible)
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef QEBUI_DSA_PLUGIN_H
#define QEBUI_DSA_PLUGIN_H

#include "qebui/dsa_device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QEBUI_DSA_PLUGIN_ABI_V1  1u
#define QEBUI_DSA_PLUGIN_MAGIC   0x51454244u /* "QEBD" */

typedef struct qebui_dsa_plugin_v1 {
    uint32_t magic;
    uint32_t abi_version;
    const char *name;
    const char *version_str;

    void (*default_config)(qebui_dsa_config_t *cfg);
    qebui_dsa_device_t *(*create)(const qebui_dsa_config_t *cfg,
                                  const qebui_dsa_host_ops_t *ops,
                                  void *opaque);
    void (*destroy)(qebui_dsa_device_t *dev);
    void (*reset)(qebui_dsa_device_t *dev);

    uint32_t (*get_bar2_size)(const qebui_dsa_device_t *dev);
    uint64_t (*bar0_read)(qebui_dsa_device_t *dev, uint64_t offset, unsigned size);
    void     (*bar0_write)(qebui_dsa_device_t *dev, uint64_t offset,
                           uint64_t value, unsigned size);
    void     (*bar2_write)(qebui_dsa_device_t *dev, uint64_t offset,
                           const void *data, size_t len);
    int      (*bar2_enqcmd)(qebui_dsa_device_t *dev, uint64_t offset,
                            const void *desc64, uint32_t pasid_override,
                            bool pasid_override_valid, bool is_supervisor);
    void     (*get_stats)(const qebui_dsa_device_t *dev, qebui_dsa_stats_t *out);
} qebui_dsa_plugin_v1_t;

typedef const qebui_dsa_plugin_v1_t *(*qebui_dsa_get_plugin_v1_fn)(void);

#if defined(_WIN32)
#define QEBUI_API __declspec(dllexport)
#else
#define QEBUI_API __attribute__((visibility("default")))
#endif

QEBUI_API const qebui_dsa_plugin_v1_t *qebui_dsa_get_plugin_v1(void);

#ifdef __cplusplus
}
#endif

#endif /* QEBUI_DSA_PLUGIN_H */
