/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0005: A received packet must not be written into a device readable
 * RX buffer. Spec 2.7.5.1 forbids writes to device readable buffers.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *buffer = rig_alloc_pages(1);
    memset(buffer, NET_RX_GUARD, PAGE_SIZE);
    vv_desc(vr, 0, buffer, 1526, 0, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0005"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    VV_TRY(net_rx_untouched(buffer, 0, "device readable RX buffer"));
    if (used && element.len)
        TFAIL("device reported %u bytes in a device readable buffer",
              element.len);
    if (!used)
        TREJECT("device left the device readable RX buffer unused");
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0005, VIRTIO_PCI_DEVICE_NET, test,
                         "RX packet is not written to a readable buffer",
                         VIRTIO_SPEC_V1_2, "5.1.6", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
