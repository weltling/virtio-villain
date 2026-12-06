/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0211: An RX chain wraps through the descriptor table end while its
 * head occupies the last available ring slot. The header is split across
 * descriptors. Spec 2.7.5 links chained descriptors through next.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t receive_single(struct virtio_dev *dev, struct vring *vr,
                                    uint32_t number)
{
    static const uint32_t lens[] = {1526};
    struct net_rx_segment segment;
    net_rx_segments_alloc(&segment, lens, 1);
    uint16_t previous = vr->used->idx;
    uint16_t head = previous % vr->size;
    vv_desc(vr, head, segment.page, segment.len, VRING_DESC_F_WRITE, 0);
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    printf("vv-n0211-packet-%u-ready\n", number);
    fflush(stdout);
    return net_rx_receive_chain(vr, previous, head, &segment, 1, number, 0);
}

static test_result_t receive_chain(struct virtio_dev *dev, struct vring *vr,
                                   const uint16_t *slots, const uint32_t *lens,
                                   unsigned count, uint32_t number)
{
    struct net_rx_segment segments[3];
    net_rx_segments_alloc(segments, lens, count);
    for (unsigned i = 0; i < count; i++)
        vv_desc(vr, slots[i], segments[i].page, lens[i],
                VRING_DESC_F_WRITE | (i + 1 < count ? VRING_DESC_F_NEXT : 0),
                i + 1 < count ? slots[i + 1] : 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, slots[0]);
    virtio_pci_kick(dev, vr->queue);
    printf("vv-n0211-packet-%u-ready\n", number);
    fflush(stdout);
    return net_rx_receive_chain(vr, previous, slots[0], segments, count,
                                number, 0);
}

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint16_t size = vr->size;
    if (size < 4)
        TSKIP("RX ring wrap requires four descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-n0211-start", NULL, NULL));
    uint32_t number = 1;
    while (vr->avail->idx != size - 1)
        VV_TRY(receive_single(dev, vr, number++));

    const uint16_t wrapped[] = {size - 1, 0, 1};
    static const uint32_t split[] = {5, 9, 1512};
    VV_TRY(receive_chain(dev, vr, wrapped, split, 3, number++));
    if (vr->avail->idx != size || vr->used->idx != size)
        TFAIL("RX chain did not reach the ring wrap");

    const uint16_t after[] = {2, 3};
    static const uint32_t header_split[] = {11, 1515};
    VV_TRY(receive_chain(dev, vr, after, header_split, 2, number));
    puts("vv-n0211-done");
    fflush(stdout);
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_Q_REQUIRES(N0211, VIRTIO_PCI_DEVICE_NET, test,
                         "RX chain wraps through the descriptor table end",
                         VIRTIO_SPEC_V1_2, "2.7.5", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
