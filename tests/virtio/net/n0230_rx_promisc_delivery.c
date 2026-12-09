/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0230: PROMISC controls delivery of foreign unicast.
 *
 * With an empty MAC table, turn PROMISC on and send a frame for another
 * unicast address, then turn it off and send another. Spec 5.1.6.5.1.1:
 * in promiscuous mode the device SHOULD receive all incoming packets,
 * and spec 5.1.6.5.2.1 says it SHOULD otherwise drop frames matching
 * neither its address nor the table. Contrary outcomes are REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES)
#define NAME "n0230"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_ALLMULTI, 0));
    VV_TRY(net_ctrl_mac_table(dev, ctrl, NULL, 0, NULL, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 1));
    static const struct net_filter_case on[] = {{1, NET_DELIVER_SHOULD}};
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, on, 1));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    static const struct net_filter_case off[] = {{2, NET_DROP_SHOULD}};
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 2, off, 1));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0230, VIRTIO_PCI_DEVICE_NET, test,
                              "PROMISC controls delivery of foreign unicast",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.1.1", 0,
                              FEATURES, 3);
