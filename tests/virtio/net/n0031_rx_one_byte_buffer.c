/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0031: A received packet larger than a 1 byte RX buffer must not
 * be written past the buffer. Spec 2.7.8.2 allows writes beyond len only
 * within the offered descriptors.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *buffer = rig_alloc_pages(1);
    memset(buffer, NET_RX_GUARD, PAGE_SIZE);
    vv_desc(vr, 0, buffer, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0031"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    VV_TRY(net_rx_untouched(buffer, 1, "1 byte RX buffer"));
    if (used && element.len > 1)
        TFAIL("device reported %u bytes in a 1 byte buffer", element.len);
    if (!used)
        TREJECT("device dropped the packet for a 1 byte buffer");
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0031, VIRTIO_PCI_DEVICE_NET, test,
                         "RX packet stays within a 1 byte buffer",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
