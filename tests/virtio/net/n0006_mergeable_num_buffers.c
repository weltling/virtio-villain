/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0006: The device replaces stale RX header values written by the driver.
 * Spec 5.1.6.4.1 requires num_buffers 1 and zero flags without offloads.
 */
#include "virtio/net_rx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    VV_TRY(vv_host_sync_wait(sync, "vv-n0006-start", NULL, NULL));
    static const uint32_t lens[] = {1526};
    struct net_rx_segment segment;
    net_rx_segments_alloc(&segment, lens, 1);
    memset(segment.page, 0xff, sizeof(struct virtio_net_hdr_mrg));
    vv_desc(vr, 0, segment.page, segment.len, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-n0006-ready");
    fflush(stdout);
    return net_rx_receive_chain(vr, previous, 0, &segment, 1, 1, 1);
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

REGISTER_TEST_Q_REQUIRES(N0006, VIRTIO_PCI_DEVICE_NET, test,
                         "RX header replaces stale driver values",
                         VIRTIO_SPEC_V1_2, "5.1.6", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
