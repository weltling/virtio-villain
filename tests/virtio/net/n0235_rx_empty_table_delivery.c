/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0235: Empty MAC table drops foreign frames only.
 *
 * Turn PROMISC and ALLMULTI off and install an empty MAC table. Spec
 * 5.1.6.5.2.1: the device SHOULD drop frames that match neither its
 * address nor the table, and spec 5.1.6.5.1.1 keeps broadcast outside
 * that filter. Foreign unicast and multicast SHOULD be dropped and
 * broadcast SHOULD arrive. Contrary outcomes are REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES)
#define NAME "n0235"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_ALLMULTI, 0));
    VV_TRY(net_ctrl_mac_table(dev, ctrl, NULL, 0, NULL, 0));
    static const struct net_filter_case cases[] = {
        {1, NET_DROP_SHOULD}, {2, NET_DROP_SHOULD}, {3, NET_DELIVER_SHOULD},
    };
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, cases, 3));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0235, VIRTIO_PCI_DEVICE_NET, test,
                              "Empty MAC table drops foreign frames only",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.2.1", 0,
                              FEATURES, 3);
