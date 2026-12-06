/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0039: An RX chain with a device readable descriptor between writable
 * ones must not receive data in the readable buffer. Spec 2.7.5.1 forbids
 * writes to device readable buffers.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 3)
        TSKIP("mixed RX chain requires three descriptors");
    uint8_t *pages[3];
    for (unsigned i = 0; i < 3; i++) {
        pages[i] = rig_alloc_pages(1);
        memset(pages[i], NET_RX_GUARD, PAGE_SIZE);
    }
    vv_desc(vr, 0, pages[0], 512, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, pages[1], 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, pages[2], 512, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    VV_TRY(net_rx_offer_and_inject(dev, vr, 0, sync, "n0039"));
    int used;
    struct vring_used_elem element;
    VV_TRY(net_rx_settle(vr, previous, &used, &element));
    VV_TRY(net_rx_untouched(pages[1], 0, "device readable RX descriptor"));
    VV_TRY(net_rx_untouched(pages[0], 512, "first writable RX descriptor"));
    VV_TRY(net_rx_untouched(pages[2], 512, "last writable RX descriptor"));
    if (used && element.len > 1024)
        TFAIL("device reported %u bytes in 1024 writable bytes", element.len);
    if (!used)
        TREJECT("device left the mixed RX chain unused");
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0039, VIRTIO_PCI_DEVICE_NET, test,
                         "RX data skips a readable descriptor in the chain",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
