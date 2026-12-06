/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0048: A mergeable RX packet larger than one buffer is not truncated.
 * Spec 5.1.6.4.1 requires all buffers but the last to be used completely
 * and num_buffers to count the buffers that hold the packet.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 3)
        TSKIP("mergeable RX requires three descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-n0048-start", NULL, NULL));
    static const uint32_t lens[] = {32, 32, 32};
    static const uint16_t heads[] = {0, 1, 2};
    struct net_rx_segment buffers[3];
    net_rx_segments_alloc(buffers, lens, 3);
    for (uint16_t i = 0; i < 3; i++)
        vv_desc(vr, i, buffers[i].page, lens[i], VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-n0048-small-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0048-injected", NULL, NULL));
    for (int elapsed = 0; elapsed < vv_host_timeout_ms() / 4; elapsed++) {
        __sync_synchronize();
        if (vr->used->idx != previous)
            TFAIL("76 byte packet completed with one 32 byte buffer");
        usleep(1000);
    }

    vring_submit(vr, 1);
    vring_submit(vr, 2);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-n0048-merge-ready");
    fflush(stdout);
    uint32_t number;
    VV_TRY(net_rx_receive_merged(vr, previous, buffers, heads, 3, &number));
    /* The device may hold or drop the first packet. */
    if (number != 1 && number != 2)
        TFAIL("merged RX delivered packet %u, expected 1 or 2", number);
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

REGISTER_TEST_Q_REQUIRES(N0048, VIRTIO_PCI_DEVICE_NET, test,
                         "mergeable RX packet spans small buffers",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         (1ULL << VIRTIO_F_VERSION_1) |
                         (1ULL << VIRTIO_NET_F_MRG_RXBUF), 2);
