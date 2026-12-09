/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0103: Device offers no feature bit reserved for future use.
 *
 * Spec 2.2 reserves feature bits 42 to 49, and the current draft
 * assigns only 42 and 43. Spec 2.2.2: the device MUST NOT offer
 * feature bits marked as reserved. Check bits 44 to 49.
 */
#include "virtio/virtio_test.h"

static test_result_t test_reserved_feature_bits(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    cfg->device_feature_select = 1;
    __sync_synchronize();
    uint32_t reserved = cfg->device_feature & (0x3fu << (44 - 32));
    cfg->device_feature_select = 0;
    if (reserved)
        TFAIL("reserved feature bits offered, word 1 mask 0x%08x", reserved);
    return TEST_PASS;
}

REGISTER_TEST_DEV(S0103, 0, test_reserved_feature_bits,
                  "Device offers no reserved feature bit",
                  VIRTIO_SPEC_V1_3, "2.2.2");
