/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0232: VLAN filter table controls tagged delivery.
 *
 * Negotiate VIRTIO_NET_F_CTRL_VLAN, turn PROMISC off and add VID 100.
 * Spec 5.1.6.5.3.1: the device MUST accept tagged packets whose VID is
 * in the table and SHOULD drop tagged packets whose VID is absent. A
 * lost VID 100 frame is FAIL and a delivered VID 200 frame is REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES | (1ULL << VIRTIO_NET_F_CTRL_VLAN))
#define NAME "n0232"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    uint16_t vid = 100;
    VV_TRY(net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_VLAN, VIRTIO_NET_CTRL_VLAN_ADD,
                    &vid, sizeof(vid)));
    static const struct net_filter_case cases[] = {
        {1, NET_DELIVER_MUST}, {2, NET_DROP_SHOULD},
    };
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, cases, 2));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0232, VIRTIO_PCI_DEVICE_NET, test,
                              "VLAN filter table controls tagged delivery",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.3.1", 0,
                              FEATURES, 3);
