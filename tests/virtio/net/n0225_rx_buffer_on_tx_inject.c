/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0225: An injected packet does not land in a buffer on transmitq.
 *
 * Spec 5.1.6: receiveq carries incoming packets and transmitq carries
 * outgoing ones. Post a writable buffer on transmitq1 as N0043 does,
 * leave receiveq1 empty and inject a packet. The device may consume
 * the descriptor as a transmission, but the packet must never be
 * written into the transmitq buffer.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint8_t *buffer = rig_alloc_pages(1);
    memset(buffer, NET_RX_GUARD, PAGE_SIZE);
    vv_desc(vr, 0, buffer, 1526, VRING_DESC_F_WRITE, 0);
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0225"));
    for (int i = 0; i < vv_host_timeout_ms(); i++)
        usleep(1000);
    return net_rx_untouched(buffer, 0, "writable transmitq buffer");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0225, VIRTIO_PCI_DEVICE_NET, test,
                         "Injected packet does not land in a transmitq buffer",
                         VIRTIO_SPEC_V1_3, "5.1.6", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
