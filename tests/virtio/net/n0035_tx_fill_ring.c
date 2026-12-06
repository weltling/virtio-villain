/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0035: Frames that fill the descriptor table all reach the host intact
 * and in order. Spec 5.1.6.2 transmits each frame unchanged.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    unsigned count = vr->size / 2 > 64 ? 64 : vr->size / 2;
    return net_tx_frames(dev, vr, sync, "n0035", 1, count, 64);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0035, VIRTIO_PCI_DEVICE_NET, test,
                         "TX frames filling the ring all reach the host",
                         VIRTIO_SPEC_V1_2, "5.1.6.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
