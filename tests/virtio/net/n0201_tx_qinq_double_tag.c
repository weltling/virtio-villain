/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0201: A frame with stacked 802.1ad and 802.1Q tags reaches the host
 * with both tags intact. Spec 5.1.6.2 transmits the frame unchanged.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    static const uint8_t tags[] = {
        0x88, 0xa8, 0x00, 0x64, 0x81, 0x00, 0x00, 0xc8, 0x08, 0x00,
    };
    VV_TRY(net_tx_start(sync, "n0201"));
    uint8_t *packet = rig_alloc_pages(1);
    uint8_t *frame = packet + NET_TX_HEADER;
    memset(frame, 0xff, 6);
    memset(frame + 6, 0x02, 6);
    memcpy(frame + 12, tags, sizeof(tags));
    vv_desc(vr, 0, packet, NET_TX_HEADER, VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, frame, 68, 0, 0);
    uint16_t previous = vr->used->idx;
    static const uint16_t heads[] = {0};
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(net_tx_complete(vr, previous, heads, 1));
    return net_tx_verify(sync, "n0201");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0201, VIRTIO_PCI_DEVICE_NET, test,
                         "TX QinQ frame reaches the host with both tags",
                         VIRTIO_SPEC_V1_2, "5.1.6.2", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
