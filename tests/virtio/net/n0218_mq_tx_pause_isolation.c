/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0218: Two transmit queues at different positions keep independent
 * progress across a host pause and, with RING_RESET, while transmitq1
 * is reset and re-enabled. Each frame reaches the host once and in order
 * within its queue. Spec 2.6.1 resets one queue without affecting others.
 */
#include "virtio/net_tx_helpers.h"

#define TX1 1
#define TX2 3

static test_result_t send(struct virtio_dev *dev, struct vring *vr,
                          uint16_t base, uint32_t first, unsigned count)
{
    uint16_t heads[8];
    uint16_t previous = vr->used->idx;
    net_tx_offer(dev, vr, base, first, count, 60, heads);
    return net_tx_complete(vr, previous, heads, count);
}

static test_result_t check(struct virtio_dev *dev, struct vv_host_sync *sync)
{
    struct vring queues[NET_MAX_QUEUES];
    uint16_t count;
    int reset = virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET);
    VV_TRY(net_two_pairs(dev, reset ? 1ULL << VIRTIO_F_RING_RESET : 0,
                         queues, &count));
    struct vring *tx1 = &queues[TX1], *tx2 = &queues[TX2];
    VV_TRY(net_tx_start(sync, "n0218"));
    VV_TRY(send(dev, tx1, 0, 0x101, 3));
    VV_TRY(send(dev, tx2, 0, 0x201, 5));

    uint16_t head1[1], head2[1];
    uint16_t previous1 = tx1->used->idx, previous2 = tx2->used->idx;
    net_tx_offer(dev, tx1, 6, 0x104, 1, 60, head1);
    net_tx_offer(dev, tx2, 10, 0x206, 1, 60, head2);
    puts("vv-n0218-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0218-resumed", NULL, NULL));
    VV_TRY(net_tx_complete(tx1, previous1, head1, 1));
    VV_TRY(net_tx_complete(tx2, previous2, head2, 1));
    VV_TRY(send(dev, tx1, 0, 0x105, 2));
    VV_TRY(send(dev, tx2, 0, 0x207, 1));
    VV_TRY(net_tx_verify(sync, "n0218"));
    if (!reset)
        return TEST_PASS;

    puts("vv-n0218-reset-ready");
    fflush(stdout);
    VV_TRY(net_tx_start(sync, "n0218-reset"));
    previous2 = tx2->used->idx;
    net_tx_offer(dev, tx2, 0, 0x208, 1, 60, head2);
    if (virtio_pci_queue_reset(dev, TX1) < 0)
        TFAIL("transmitq1 did not reset");
    VV_TRY(net_tx_complete(tx2, previous2, head2, 1));
    struct vring fresh;
    vring_alloc(&fresh, tx1->size);
    vring_attach(dev, &fresh, TX1);
    VV_TRY(send(dev, &fresh, 0, 0x107, 1));
    VV_TRY(send(dev, tx2, 0, 0x209, 1));
    return net_tx_verify(sync, "n0218-reset");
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

REGISTER_TEST_DEV_REQUIRES(N0218, VIRTIO_PCI_DEVICE_NET, test,
                           "two TX queues stay independent across pause",
                           VIRTIO_SPEC_V1_3, "2.6.1",
                           (1ULL << VIRTIO_F_VERSION_1) |
                           (1ULL << VIRTIO_NET_F_MQ) |
                           (1ULL << VIRTIO_NET_F_CTRL_VQ), 5);
