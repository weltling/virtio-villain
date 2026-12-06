/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0052: A frame of one byte must complete and must not reach the host
 * corrupted. The host may drop such a short frame or pad it with zeros.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    VV_TRY(net_tx_start(sync, "n0052"));
    uint8_t *packet = rig_alloc_pages(1);
    packet[NET_TX_HEADER] = 0x42;
    vv_desc(vr, 0, packet, NET_TX_HEADER, VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, packet + NET_TX_HEADER, 1, 0, 0);
    uint16_t previous = vr->used->idx;
    static const uint16_t heads[] = {0};
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(net_tx_complete(vr, previous, heads, 1));
    return net_tx_verify(sync, "n0052");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0052, VIRTIO_PCI_DEVICE_NET, test,
                         "TX one byte frame completes without corruption",
                         VIRTIO_SPEC_V1_2, "5.1.6.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
