/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0069: A received packet spans a three descriptor RX chain.
 * Spec 5.1.6.3.1 allows one receive buffer to span several descriptors.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 3)
        TSKIP("RX chain requires three descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-n0069-start", NULL, NULL));
    static const uint32_t lens[] = {sizeof(struct virtio_net_hdr_mrg), 32, 1482};
    struct net_rx_segment segments[3];
    net_rx_segments_alloc(segments, lens, 3);
    for (uint16_t i = 0; i < 3; i++)
        vv_desc(vr, i, segments[i].page, lens[i],
                VRING_DESC_F_WRITE | (i < 2 ? VRING_DESC_F_NEXT : 0), i + 1);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-n0069-ready");
    fflush(stdout);
    return net_rx_receive_chain(vr, previous, 0, segments, 3, 1, 0);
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

REGISTER_TEST_Q_REQUIRES(N0069, VIRTIO_PCI_DEVICE_NET, test,
                         "RX packet spans a three descriptor chain",
                         VIRTIO_SPEC_V1_2, "5.1.6.4", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
