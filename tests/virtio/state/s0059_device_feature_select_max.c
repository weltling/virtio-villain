/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0059: state_device_feature_select_max
 *
 * Set device_feature_select to UINT32_MAX, read device_feature.
 * Spec 4.1.4.3.1 presents the offered bits starting at select * 32
 * and spec 2.2 reserves bits 128 and above, so the value must be
 * zero. The device must not crash and the read must not stall the
 * bus.
 */
#include "virtio/virtio_test.h"

static test_result_t test_state_dev_feat_max(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    cfg->device_feature_select = 0xFFFFFFFF;
    __sync_synchronize();
    uint32_t v = cfg->device_feature;

    /* Restore */
    cfg->device_feature_select = 0;
    __sync_synchronize();

    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    if (v != 0)
        TFAIL("device_feature_select 0xffffffff reads 0x%08x, expected 0", v);
    return TEST_PASS;
}

REGISTER_TEST_DEV(S0059, VIRTIO_PCI_DEVICE_BLK, test_state_dev_feat_max,
                  "device_feature_select set to UINT32_MAX",
                  VIRTIO_SPEC_V1_2, "4.1.4.3.1");
