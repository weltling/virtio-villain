/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0213: A mergeable RX packet spans buffers across the available and
 * used ring wrap. Spec 5.1.6.4.1 requires all buffers but the last to
 * be used completely and num_buffers to count them.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    uint16_t size = vr->size;
    if (size < 4)
        TSKIP("mergeable RX wrap requires four descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-n0213-start", NULL, NULL));
    static const uint32_t large[] = {1526};
    uint32_t number = 1;
    while (vr->avail->idx != size - 1) {
        struct net_rx_segment segment;
        net_rx_segments_alloc(&segment, large, 1);
        uint16_t previous = vr->used->idx;
        uint16_t head = previous % size;
        vv_desc(vr, head, segment.page, segment.len, VRING_DESC_F_WRITE, 0);
        vring_submit(vr, head);
        virtio_pci_kick(dev, vr->queue);
        printf("vv-n0213-packet-%u-ready\n", number);
        fflush(stdout);
        VV_TRY(net_rx_receive_chain(vr, previous, head, &segment, 1,
                                    number++, 1));
    }

    static const uint32_t small[] = {32, 32, 32};
    const uint16_t heads[] = {size - 1, 0, 1};
    struct net_rx_segment buffers[3];
    net_rx_segments_alloc(buffers, small, 3);
    uint16_t previous = vr->used->idx;
    for (unsigned i = 0; i < 3; i++) {
        vv_desc(vr, heads[i], buffers[i].page, small[i], VRING_DESC_F_WRITE, 0);
        vring_submit(vr, heads[i]);
    }
    virtio_pci_kick(dev, vr->queue);
    printf("vv-n0213-packet-%u-ready\n", number);
    fflush(stdout);
    uint32_t received;
    VV_TRY(net_rx_receive_merged(vr, previous, buffers, heads, 3, &received));
    if (received != number)
        TFAIL("merged RX delivered packet %u, expected %u", received, number);
    puts("vv-n0213-done");
    fflush(stdout);
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_MRG_RXBUF))
        TSKIP("MRG_RXBUF unavailable");
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_Q_REQUIRES(N0213, VIRTIO_PCI_DEVICE_NET, test,
                         "mergeable RX packet spans the ring wrap",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         (1ULL << VIRTIO_F_VERSION_1) |
                         (1ULL << VIRTIO_NET_F_MRG_RXBUF), 2);
