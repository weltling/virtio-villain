/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0264: Offered net features have their dependencies offered.
 *
 * Spec 2.2.2: the device MUST NOT offer a feature which requires
 * another feature which was not offered. Spec 5.1.3.1 lists the net
 * dependencies. Read all offered feature words and check each rule.
 */
#include "virtio/net_features.h"

static test_result_t test_net_feature_dependencies(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    unsigned __int128 offered = 0;
    for (unsigned word = 0; word < 4; word++) {
        cfg->device_feature_select = word;
        __sync_synchronize();
        offered |= (unsigned __int128)cfg->device_feature << (32 * word);
    }
    cfg->device_feature_select = 0;

    const struct net_feature_rule *rule = net_features_violation(offered);
    if (rule)
        TFAIL("%s offered without the features it requires, word 0 "
              "0x%08x word 1 0x%08x", rule->name, (uint32_t)offered,
              (uint32_t)(offered >> 32));
    return TEST_PASS;
}

REGISTER_TEST_DEV(N0264, VIRTIO_PCI_DEVICE_NET, test_net_feature_dependencies,
                  "Offered net features have their dependencies offered",
                  VIRTIO_SPEC_V1_3, "5.1.3.1");
