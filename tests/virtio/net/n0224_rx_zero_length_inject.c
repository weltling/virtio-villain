/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0224: An injected packet is not written into a zero length buffer.
 *
 * Spec 2.7.8.2: the device MUST write at least len bytes to the buffer
 * before updating the used index. A zero length writable descriptor
 * holds no bytes, so the device can only leave it unused or return it
 * with length 0. Post one such buffer, inject a packet and require
 * that the backing page stays untouched.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *buffer = rig_alloc_pages(1);
    memset(buffer, NET_RX_GUARD, PAGE_SIZE);
    vv_desc(vr, 0, buffer, 0, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0224"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    VV_TRY(net_rx_untouched(buffer, 0, "zero length RX buffer"));
    if (used && (element.id != 0 || element.len))
        TFAIL("zero length RX buffer used with ID %u and length %u",
              element.id, element.len);
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0224, VIRTIO_PCI_DEVICE_NET, test,
                         "Injected packet is not written to a zero length buffer",
                         VIRTIO_SPEC_V1_3, "2.7.8.2", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
