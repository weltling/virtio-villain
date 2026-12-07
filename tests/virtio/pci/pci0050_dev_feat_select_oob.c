/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0050: Read device_feature_select beyond 1.
 *
 * Spec 4.1.4.3: device_feature_select selects which 32-bit slice
 * of feature bits is exposed. Slices 2 and 3 hold device type bits
 * 64 to 127. Spec 2.2 reserves bits 128 and above, so the device
 * must read back 0 for slices 4 and higher and not crash.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_dev_feat_select_oob(struct virtio_dev *dev)
{
    for (uint32_t sel = 2; sel < 8; sel++) {
        dev->common->device_feature_select = sel;
        __sync_synchronize();
        uint32_t features = dev->common->device_feature;
        if (sel >= 4 && features != 0) {
            dev->common->device_feature_select = 0;
            TFAIL("device_feature_select %u reads 0x%08x, expected 0",
                  sel, features);
        }
    }
    dev->common->device_feature_select = 0;
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0050, 0, test_pci_dev_feat_select_oob,
                  "device_feature_select beyond defined slices",
                  VIRTIO_SPEC_V1_2, "4.1.4.3");
