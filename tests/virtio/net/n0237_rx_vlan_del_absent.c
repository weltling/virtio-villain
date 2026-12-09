/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0237: Deleting an absent VID keeps the VLAN table.
 *
 * Negotiate VIRTIO_NET_F_CTRL_VLAN, turn PROMISC off, add VID 100 and
 * delete VID 300, which was never added. The deletion may be
 * acknowledged either way. Spec 5.1.6.5.3.1: the device MUST still
 * accept VID 100 frames and SHOULD drop VID 300 frames. A lost VID 100
 * frame is FAIL and a delivered VID 300 frame is REJECT.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES | (1ULL << VIRTIO_NET_F_CTRL_VLAN))
#define NAME "n0237"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    uint16_t vid = 100;
    VV_TRY(net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_VLAN, VIRTIO_NET_CTRL_VLAN_ADD,
                    &vid, sizeof(vid)));
    vid = 300;
    uint8_t status;
    VV_TRY(net_ctrl_status(dev, ctrl, VIRTIO_NET_CTRL_VLAN,
                           VIRTIO_NET_CTRL_VLAN_DEL, &vid, sizeof(vid),
                           &status));
    if (status != VIRTIO_NET_OK && status != VIRTIO_NET_ERR)
        TFAIL("VLAN_DEL status %u is neither OK nor ERR", status);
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

REGISTER_TEST_DUAL_Q_REQUIRES(N0237, VIRTIO_PCI_DEVICE_NET, test,
                              "Deleting an absent VID keeps the VLAN table",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.3.1", 0,
                              FEATURES, 3);
