/* SPDX-License-Identifier: Apache-2.0 */
/*
 * M0023: mmio_queue_reset_register
 *
 * Write 1 to QueueReset (offset 0x0c0) while a queue is enabled.
 * Spec v1.3 4.2.2.2: when VIRTIO_F_RING_RESET is negotiated,
 * writing 1 to this register resets the selected queue. After
 * reset, QueueReady must read 0.
 */
#include "virtio/mmio_helpers.h"

static test_result_t do_test(struct virtio_mmio_dev *dev)
{
    /* Initialize device with VIRTIO_F_RING_RESET negotiated (spec 4.2.2.2) */
    if (virtio_mmio_init_features(dev, 1ULL << VIRTIO_F_RING_RESET) < 0)
        return TEST_SKIP;

    /* Select and enable queue 0 so QueueReady is actually 1 before reset */
    mmio_write32(dev, VIRTIO_MMIO_QUEUE_SEL, 0);
    uint32_t max_q = mmio_read32(dev, VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max_q == 0)
        return TEST_SKIP;

    struct vring vr;
    uint16_t qsize = max_q < 16 ? (uint16_t)max_q : 16;
    if (vring_alloc(&vr, qsize) < 0)
        return TEST_SKIP;
    VV_TRY(mmio_bind_queue(dev, &vr, 0));
    if (mmio_read32(dev, VIRTIO_MMIO_QUEUE_READY) != 1)
        TFAIL("QueueReady did not become 1 after activation");

    uint32_t st = mmio_read32(dev, VIRTIO_MMIO_STATUS);
    mmio_write32(dev, VIRTIO_MMIO_STATUS, st | VIRTIO_MMIO_STATUS_DRIVER_OK);

    /* Write QueueReset = 1 */
    mmio_write32(dev, VIRTIO_MMIO_QUEUE_RESET, 1);

    for (int i = 0; i < 1000; i++) {
        __sync_synchronize();
        if (mmio_read32(dev, VIRTIO_MMIO_QUEUE_RESET) == 0)
            break;
        usleep(1000);
    }
    if (mmio_read32(dev, VIRTIO_MMIO_QUEUE_RESET) != 0)
        TFAIL("QueueReset did not clear");

    /* After reset completes, QueueReady must be 0 */
    uint32_t ready = mmio_read32(dev, VIRTIO_MMIO_QUEUE_READY);
    if (ready != 0)
        TFAIL("ready != 0 after QueueReset");

    return TEST_PASS;
}

REGISTER_TEST_MMIO(M0023, do_test,
    "QueueReset register resets selected queue",
    VIRTIO_SPEC_V1_3, "4.2.2.2");
