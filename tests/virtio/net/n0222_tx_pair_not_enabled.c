/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0222: A frame offered on transmitq2 before VQ_PAIRS_SET enables the
 * second pair must not disturb the device. Spec 5.1.6.5.6.1 lets the
 * driver queue packets only on transmitq1 before that command, so the
 * device may send, drop or ignore the frame. It must not corrupt it,
 * and transmitq1 must keep working afterwards.
 */
#include "virtio/net_tx_helpers.h"

#define TX1 1
#define TX2 3

static test_result_t check(struct virtio_dev *dev, struct vv_host_sync *sync)
{
    struct vring queues[NET_MAX_QUEUES];
    uint16_t count;
    VV_TRY(net_mq_attach(dev, 0, queues, &count));
    struct vring *tx1 = &queues[TX1], *tx2 = &queues[TX2];
    VV_TRY(net_tx_start(sync, "n0222"));

    uint16_t head2[1];
    uint16_t previous2 = tx2->used->idx;
    net_tx_offer(dev, tx2, 0, 2, 1, 60, head2);
    int used = 0;
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        __sync_synchronize();
        uint16_t progress = tx2->used->idx - previous2;
        if (progress > 1)
            TFAIL("transmitq2 used %u buffers for one frame", progress);
        if (progress == 1 && !used) {
            if (tx2->used->ring[previous2 % tx2->size].id != head2[0])
                TFAIL("transmitq2 completion ID %u, expected %u",
                      tx2->used->ring[previous2 % tx2->size].id, head2[0]);
            used = 1;
        }
        usleep(1000);
    }
    uint8_t status = dev->common->device_status;
    if (status & VIRTIO_STATUS_NEEDS_RESET)
        TREJECT("device requested a reset after transmitq2 was used");
    if (status & VIRTIO_STATUS_FAILED || !(status & VIRTIO_STATUS_DRIVER_OK))
        TFAIL("device status 0x%02x after transmitq2 was used", status);

    uint16_t head1[1];
    uint16_t previous1 = tx1->used->idx;
    net_tx_offer(dev, tx1, 0, 1, 1, 60, head1);
    VV_TRY(net_tx_complete(tx1, previous1, head1, 1));
    VV_TRY(net_tx_verify(sync, "n0222"));
    if (!used)
        TREJECT("device ignored transmitq2 before the pair was enabled");
    return TEST_PASS;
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

REGISTER_TEST_DEV_REQUIRES(N0222, VIRTIO_PCI_DEVICE_NET, test,
                           "TX on a pair that was not enabled stays harmless",
                           VIRTIO_SPEC_V1_3, "5.1.6.5.6",
                           (1ULL << VIRTIO_F_VERSION_1) |
                           (1ULL << VIRTIO_NET_F_MQ) |
                           (1ULL << VIRTIO_NET_F_CTRL_VQ), 5);
