/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0137: A minimal frame placed directly after its header in one
 * descriptor reaches the host intact. Spec 5.1.6.2 transmits the frame
 * unchanged and 2.7.4 lets one descriptor hold both parts.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    VV_TRY(net_tx_start(sync, "n0137"));
    uint8_t *packet = net_tx_packet(1, 60);
    vv_desc(vr, 0, packet, NET_TX_HEADER + 60, 0, 0);
    uint16_t previous = vr->used->idx;
    static const uint16_t heads[] = {0};
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(net_tx_complete(vr, previous, heads, 1));
    return net_tx_verify(sync, "n0137");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0137, VIRTIO_PCI_DEVICE_NET, test,
                         "TX minimal frame in one descriptor reaches the host",
                         VIRTIO_SPEC_V1_2, "5.1.6.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
