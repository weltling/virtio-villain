/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0194: A received packet spans a chain as long as the ring. Spec 2.7.5
 * allows chains up to the queue size and 2.7.8.2 limits writes to the
 * offered descriptors.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint16_t count = vr->size;
    uint32_t each = 128 / count ? 128 / count : 1;
    uint32_t *lens = rig_alloc_pages(1);
    struct net_rx_segment *segments = rig_alloc_pages(2);
    for (uint16_t i = 0; i < count; i++)
        lens[i] = each;
    if (count * each < sizeof(struct virtio_net_hdr_mrg) + 64)
        TSKIP("ring too short for the packet");
    net_rx_segments_alloc(segments, lens, count);
    for (uint16_t i = 0; i < count; i++)
        vv_desc(vr, i, segments[i].page, each,
                VRING_DESC_F_WRITE | (i + 1 < count ? VRING_DESC_F_NEXT : 0),
                i + 1 < count ? i + 1 : 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0194"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    if (!used)
        TREJECT("device did not accept a %u descriptor RX chain", count);
    if (element.id != 0)
        TFAIL("RX completion ID %u, expected 0", element.id);
    uint8_t *packet = rig_alloc_pages(1);
    VV_TRY(net_rx_gather(segments, count, element.len, packet));
    return net_rx_check_packet(packet, element.len, 1, 0);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0194, VIRTIO_PCI_DEVICE_NET, test,
                         "RX packet spans a chain as long as the ring",
                         VIRTIO_SPEC_V1_2, "2.7.5", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
