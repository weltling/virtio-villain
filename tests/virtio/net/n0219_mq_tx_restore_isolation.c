/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0219: Two transmit queues at different positions keep independent
 * progress across an actual state restoration. No frame is sent again
 * and later frames reach the host once and in order within their queue.
 * Spec 2.7.13 transmits each available buffer once.
 */
#include "virtio/net_tx_helpers.h"

#define TX1 1
#define TX2 3

static test_result_t send(struct virtio_dev *dev, struct vring *vr,
                          uint32_t first, unsigned count)
{
    uint16_t heads[8];
    uint16_t previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, first, count, 60, heads);
    return net_tx_complete(vr, previous, heads, count);
}

static test_result_t check(struct virtio_dev *dev, struct vv_host_sync *sync)
{
    struct vring queues[NET_MAX_QUEUES];
    uint16_t count;
    VV_TRY(net_two_pairs(dev, 0, queues, &count));
    struct vring *tx1 = &queues[TX1], *tx2 = &queues[TX2];
    VV_TRY(net_tx_start(sync, "n0219"));
    VV_TRY(send(dev, tx1, 0x101, 3));
    VV_TRY(send(dev, tx2, 0x201, 5));
    puts("vv-n0219-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-n0219-saved", "vv-n0219-restored",
                             &matched));
    if (matched == 0) {
        puts("vv-n0219-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-n0219-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    VV_TRY(send(dev, tx1, 0x104, 2));
    VV_TRY(send(dev, tx2, 0x206, 1));
    return net_tx_verify(sync, "n0219");
}

static test_result_t test(struct virtio_dev *dev)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_DEV_REQUIRES(N0219, VIRTIO_PCI_DEVICE_NET, test,
                           "two TX queues stay independent across restore",
                           VIRTIO_SPEC_V1_2, "2.7.13",
                           (1ULL << VIRTIO_F_VERSION_1) |
                           (1ULL << VIRTIO_NET_F_MQ) |
                           (1ULL << VIRTIO_NET_F_CTRL_VQ), 5);
