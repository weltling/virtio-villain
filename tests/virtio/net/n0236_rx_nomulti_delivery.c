/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0236: NOMULTI drops multicast even with ALLMULTI on.
 *
 * Negotiate VIRTIO_NET_F_CTRL_RX_EXTRA, turn PROMISC off, ALLMULTI on
 * and NOMULTI on. Spec 5.1.6.5.1.1: with multicast receive suppressed
 * the device SHOULD NOT send multicast packets, even with ALLMULTI on,
 * and the filter SHOULD NOT apply to broadcast. Contrary outcomes are
 * REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES | (1ULL << VIRTIO_NET_F_CTRL_RX_EXTRA))
#define NAME "n0236"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_ALLMULTI, 1));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_NOMULTI, 1));
    static const struct net_filter_case cases[] = {
        {1, NET_DROP_SHOULD}, {2, NET_DELIVER_SHOULD},
    };
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, cases, 2));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0236, VIRTIO_PCI_DEVICE_NET, test,
                              "NOMULTI drops multicast even with ALLMULTI on",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.1.1", 0,
                              FEATURES, 3);
