/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0115: An RX buffer with the maximum descriptor length either receives
 * the exact packet or is refused. A wrong length or corrupted data shows
 * an overflow in the length calculations of the device.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *buffer = rig_alloc_pages(1);
    memset(buffer, NET_RX_GUARD, PAGE_SIZE);
    vv_desc(vr, 0, buffer, 0xffffffffu, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0115"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    if (!used || !element.len)
        TREJECT("device refused the maximum length RX descriptor");
    if (element.id != 0)
        TFAIL("RX completion ID %u, expected 0", element.id);
    return net_rx_check_packet(buffer, element.len, 1, 0);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0115, VIRTIO_PCI_DEVICE_NET, test,
                         "RX into a maximum length descriptor stays exact",
                         VIRTIO_SPEC_V1_2, "5.1.6", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
