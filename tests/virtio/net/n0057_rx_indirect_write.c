/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0057: An RX packet is delivered through an indirect table whose
 * descriptor also sets WRITE. Spec 2.7.5.3.2 requires the device to
 * ignore that flag and leave the table itself untouched.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    static const uint32_t lens[] = {1526};
    struct net_rx_segment segment;
    net_rx_segments_alloc(&segment, lens, 1);
    uint8_t *table = rig_alloc_pages(1);
    memset(table, NET_RX_GUARD, PAGE_SIZE);
    struct vring_desc entry = {
        .addr = rig_virt_to_phys(segment.page),
        .len = segment.len,
        .flags = VRING_DESC_F_WRITE,
    };
    memcpy(table, &entry, sizeof(entry));
    vv_desc(vr, 0, table, sizeof(entry),
            VRING_DESC_F_INDIRECT | VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0057"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    if (memcmp(table, &entry, sizeof(entry)))
        TFAIL("device wrote the indirect descriptor table");
    VV_TRY(net_rx_untouched(table, sizeof(entry), "indirect descriptor table"));
    if (!used)
        TFAIL("device did not deliver the packet through the indirect table");
    if (element.id != 0)
        TFAIL("indirect RX completion ID %u, expected 0", element.id);
    uint8_t *packet = rig_alloc_pages(1);
    VV_TRY(net_rx_gather(&segment, 1, element.len, packet));
    return net_rx_check_packet(packet, element.len, 1, 0);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0057, VIRTIO_PCI_DEVICE_NET, test,
                         "RX through an indirect table marked WRITE",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         (1ULL << VIRTIO_F_VERSION_1) |
                         (1ULL << VIRTIO_F_INDIRECT_DESC), 2);
