/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0265: Net device accepts each valid feature subset.
 *
 * Spec 2.2.2: the device SHOULD accept any valid subset of features
 * the driver accepts. For each offered feature, drop it together with
 * the features that require it under spec 5.1.3.1. VERSION_1,
 * ACCESS_PLATFORM and ORDER_PLATFORM stay accepted. A refusal is
 * REJECT.
 */
#include "virtio/feature_subset.h"
#include "virtio/net_features.h"

static test_result_t test_net_feature_subsets(struct virtio_dev *dev)
{
    return vv_check_feature_subsets(dev, net_features_close);
}

REGISTER_TEST_DEV(N0265, VIRTIO_PCI_DEVICE_NET, test_net_feature_subsets,
                  "Net device accepts each valid feature subset",
                  VIRTIO_SPEC_V1_3, "2.2.2");
