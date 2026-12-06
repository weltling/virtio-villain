/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0214: A TX chain wraps through the descriptor table end while its
 * head occupies the last available ring slot. The header and the frame
 * are split across descriptors. Spec 2.7.4.1 forbids assumptions about
 * the descriptor layout and 2.7.5 links descriptors through next.
 */
#include "virtio/net_tx_helpers.h"

#define FRAME 60

static test_result_t send(struct virtio_dev *dev, struct vring *vr,
                          const uint16_t *slots, const uint32_t *lens,
                          unsigned count, uint32_t number)
{
    uint8_t *packet = net_tx_packet(number, FRAME);
    uint32_t offset = 0;
    for (unsigned i = 0; i < count; i++) {
        vv_desc(vr, slots[i], packet + offset, lens[i],
                i + 1 < count ? VRING_DESC_F_NEXT : 0,
                i + 1 < count ? slots[i + 1] : 0);
        offset += lens[i];
    }
    if (offset != NET_TX_HEADER + FRAME)
        TFAIL("TX chain covers %u of %zu bytes", offset, NET_TX_HEADER + FRAME);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, slots[0]);
    virtio_pci_kick(dev, vr->queue);
    return vv_wait_used_one(vr, previous, slots[0], NULL, vv_host_timeout_ms());
}

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint16_t size = vr->size;
    if (size < 5)
        TSKIP("TX ring wrap requires five descriptors");
    VV_TRY(net_tx_start(sync, "n0214"));
    uint32_t number = 1;
    const uint32_t whole[] = {NET_TX_HEADER + FRAME};
    while (vr->avail->idx != size - 1) {
        const uint16_t slot[] = {vr->avail->idx % size};
        VV_TRY(send(dev, vr, slot, whole, 1, number++));
    }
    const uint16_t wrapped[] = {size - 1, 0, 1, 2};
    static const uint32_t split[] = {5, 7, 30, 30};
    VV_TRY(send(dev, vr, wrapped, split, 4, number++));
    const uint16_t after[] = {3, 4};
    static const uint32_t header_split[] = {11, 1 + FRAME};
    VV_TRY(send(dev, vr, after, header_split, 2, number));
    return net_tx_verify(sync, "n0214");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0214, VIRTIO_PCI_DEVICE_NET, test,
                         "TX chain wraps through the descriptor table end",
                         VIRTIO_SPEC_V1_2, "2.7.5", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
