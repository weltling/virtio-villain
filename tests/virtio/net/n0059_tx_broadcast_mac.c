/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0059: A broadcast frame reaches the host without filtering.
 * Spec 5.1.6.2 transmits the frame that follows the header unchanged.
 * The host compares every captured byte.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    return net_tx_frames(dev, vr, sync, "n0059", 1, 1, 60);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0059, VIRTIO_PCI_DEVICE_NET, test,
                         "TX broadcast frame reaches the host intact",
                         VIRTIO_SPEC_V1_2, "5.1.6.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
