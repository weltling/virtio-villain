/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0233: MAC_ADDR_SET moves delivery to the new address.
 *
 * Negotiate VIRTIO_NET_F_MAC, turn PROMISC and ALLMULTI off, empty the
 * MAC table and set a new device address. Spec 5.1.6.5.2.1: the device
 * MUST update mac in the configuration before it consumes the command,
 * so a stale mac is FAIL. It SHOULD drop frames for the old address,
 * which then matches neither the address nor the table.
 */
#include "virtio/net_filter_helpers.h"

#define FEATURES (NET_FILTER_FEATURES | (1ULL << VIRTIO_NET_F_MAC))
#define NAME "n0233"

static test_result_t check(struct virtio_dev *dev, struct vring *rx,
                           struct vring *ctrl, struct net_filter_rx *state)
{
    test_result_t verdict = TEST_PASS;
    static const uint8_t address[6] = {0x02, 0x56, 0x56, 0x56, 0x56, 0x03};
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_PROMISC, 0));
    VV_TRY(net_ctrl_rx(dev, ctrl, VIRTIO_NET_CTRL_RX_ALLMULTI, 0));
    VV_TRY(net_ctrl_mac_table(dev, ctrl, NULL, 0, NULL, 0));
    VV_TRY(net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_MAC,
                    VIRTIO_NET_CTRL_MAC_ADDR_SET, address, sizeof(address)));
    if (!dev->device_cfg || dev->device_cfg_length < 6)
        TFAIL("device configuration lacks mac");
    for (unsigned i = 0; i < 6; i++)
        if (((volatile uint8_t *)dev->device_cfg)[i] != address[i])
            TFAIL("configuration mac byte %u is 0x%02x after MAC_ADDR_SET",
                  i, ((volatile uint8_t *)dev->device_cfg)[i]);
    static const struct net_filter_case cases[] = {
        {1, NET_DELIVER_SHOULD}, {2, NET_DROP_SHOULD},
    };
    NET_FILTER_TRY(verdict, net_filter_round(dev, rx, state, NAME, 1, cases, 2));
    return verdict;
}

static test_result_t test(struct virtio_dev *dev, struct vring *rx,
                          struct vring *ctrl)
{
    return net_filter_run(dev, rx, ctrl, NAME, FEATURES, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0233, VIRTIO_PCI_DEVICE_NET, test,
                              "MAC_ADDR_SET moves delivery to the new address",
                              VIRTIO_SPEC_V1_3, "5.1.6.5.2.1", 0,
                              FEATURES, 3);
