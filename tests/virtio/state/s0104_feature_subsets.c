/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0104: Block device accepts each valid feature subset.
 *
 * Spec 2.2.2: the device SHOULD accept any valid subset of features
 * the driver accepts. Negotiate all offered features, then each set
 * with one feature left out. VERSION_1, ACCESS_PLATFORM and
 * ORDER_PLATFORM stay accepted because spec 6.2 lets the device fail
 * without them. A refusal is REJECT.
 */
#include "virtio/feature_subset.h"

static test_result_t test_blk_feature_subsets(struct virtio_dev *dev)
{
    return vv_check_feature_subsets(dev, NULL);
}

REGISTER_TEST_DEV(S0104, VIRTIO_PCI_DEVICE_BLK, test_blk_feature_subsets,
                  "Block device accepts each valid feature subset",
                  VIRTIO_SPEC_V1_3, "2.2.2");
