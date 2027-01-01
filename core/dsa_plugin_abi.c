/*
 * Qebui - Exported Dynamic Plugin ABI v1 Entry Point
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "qebui/dsa_plugin.h"

static const qebui_dsa_plugin_v1_t k_plugin_v1 = {
    .magic         = QEBUI_DSA_PLUGIN_MAGIC,
    .abi_version   = QEBUI_DSA_PLUGIN_ABI_V1,
    .name          = "qebui-intel-dsa",
    .version_str   = "1.0.0",
    .default_config = qebui_dsa_default_config,
    .create        = qebui_dsa_create,
    .destroy       = qebui_dsa_destroy,
    .reset         = qebui_dsa_reset,
    .get_bar2_size = qebui_dsa_get_bar2_size,
    .bar0_read     = qebui_dsa_bar0_read,
    .bar0_write    = qebui_dsa_bar0_write,
    .bar2_write    = qebui_dsa_bar2_write,
    .bar2_enqcmd   = qebui_dsa_bar2_enqcmd,
    .get_stats     = qebui_dsa_get_stats,
};

QEBUI_API const qebui_dsa_plugin_v1_t *qebui_dsa_get_plugin_v1(void)
{
    return &k_plugin_v1;
}
