/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0231: MAC table controls unicast and multicast delivery.
 *
 * With PROMISC and ALLMULTI off, install one unicast and one multicast
 * address with MAC_TABLE_SET. Spec 5.1.6.5.2.1: the device MUST update
 * the table before it consumes the command and SHOULD drop frames that
 * match neither its address nor the table. Send listed and unlisted
 * frames of both kinds. Contrary outcomes are REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES)
#define NAME "n0231"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    static const uint8_t unicast[6] = {0x02, 0x56, 0x56, 0x56, 0x56, 0x02};
    static const uint8_t multicast[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01};
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_ALLMULTI, 0));
    VV_TRY(net_ctrl_mac_table(dev, ctrl, unicast, 1, multicast, 1));
    static const struct net_filter_case cases[] = {
        {1, NET_DELIVER_SHOULD}, {2, NET_DROP_SHOULD},
        {3, NET_DELIVER_SHOULD}, {4, NET_DROP_SHOULD},
    };
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, cases, 4));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0231, VIRTIO_PCI_DEVICE_NET, test,
                              "MAC table controls unicast and multicast delivery",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.2.1", 0,
                              FEATURES, 3);
