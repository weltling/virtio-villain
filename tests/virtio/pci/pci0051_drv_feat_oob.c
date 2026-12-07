/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0051: Write driver_feature outside valid select.
 *
 * Set driver_feature_select to a value >1 and write nonzero bits
 * to driver_feature. The device may ignore the write or present
 * the invalid bits, so only liveness is checked.
 *
 * Spec 4.1.4.3.1.
 */
#include "virtio/virtio_test.h"

static test_result_t test_pci_drv_feat_oob(struct virtio_dev *dev)
{
    dev->common->driver_feature_select = 5;
    __sync_synchronize();
    dev->common->driver_feature = 0xDEADBEEF;
    __sync_synchronize();
    dev->common->driver_feature_select = 0;
    return TEST_PASS;
}

REGISTER_TEST_DEV(PCI0051, 0, test_pci_drv_feat_oob,
                  "driver_feature write to undefined slice",
                  VIRTIO_SPEC_V1_2, "4.1.4.3");
