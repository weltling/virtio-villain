/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0234: NOBCAST controls delivery of broadcast.
 *
 * Negotiate VIRTIO_NET_F_CTRL_RX_EXTRA, turn PROMISC off and NOBCAST
 * on, send a broadcast frame, then turn it off and send another. Spec
 * 5.1.6.5.1.1: with broadcast receive suppressed the device SHOULD NOT
 * send broadcast packets to the driver. Spec 5.1.6.5.2.1 does not
 * filter broadcast by address, so the second frame SHOULD arrive.
 * Contrary outcomes are REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES | (1ULL << VIRTIO_NET_F_CTRL_RX_EXTRA))
#define NAME "n0234"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_NOBCAST, 1));
    static const struct net_filter_case on[] = {{1, NET_DROP_SHOULD}};
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, on, 1));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_NOBCAST, 0));
    static const struct net_filter_case off[] = {{2, NET_DELIVER_SHOULD}};
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 2, off, 1));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0234, VIRTIO_PCI_DEVICE_NET, test,
                              "NOBCAST controls delivery of broadcast",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.1.1", 0,
                              FEATURES, 3);
