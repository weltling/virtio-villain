/* SPDX-License-Identifier: Apache-2.0 */
/*
 * M0024: mmio_queue_reset_readback
 *
 * Write 1 to QueueReset, then read QueueReset back. Spec v1.3
 * 4.2.2.2: reading QueueReset returns 1 while the reset is in
 * progress, and 0 once complete.
 */
#include "virtio/mmio_helpers.h"

static test_result_t do_test(struct virtio_mmio_dev *dev)
{
    /* Initialize device with VIRTIO_F_RING_RESET negotiated (spec 4.2.2.2) */
    if (virtio_mmio_init_features(dev, 1ULL << VIRTIO_F_RING_RESET) < 0)
        return TEST_SKIP;

    /* Select and enable queue 0 before resetting it */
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

    /* Trigger queue reset */
    mmio_write32(dev, VIRTIO_MMIO_QUEUE_RESET, 1);

    /* Read back. The value should be 1 (in progress) or 0 (done).
     * Any other value is invalid. */
    uint32_t val = mmio_read32(dev, VIRTIO_MMIO_QUEUE_RESET);
    if (val != 0 && val != 1)
        TFAIL("val != 0 && val != 1");

    return TEST_PASS;
}

REGISTER_TEST_MMIO(M0024, do_test,
    "QueueReset readback shows valid state",
    VIRTIO_SPEC_V1_3, "4.2.2.2");
