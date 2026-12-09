/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0099: Without EVENT_IDX, flags 1 suppresses interrupts.
 *
 * Spec 2.7.7.2: if VIRTIO_F_EVENT_IDX is not negotiated and flags is
 * 1, the device SHOULD NOT send a notification after using a buffer.
 * An MSI-X interrupt for the completed read is REJECT.
 */
#include "virtio/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    struct vring *vr = &ctx->queue[0];
    MSIX_CHECK(msix_activate(ctx, 0, 0));
    MSIX_CHECK(msix_vector_mask(ctx, 0, 0));
    vr->avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
    __sync_synchronize();
    uint64_t before[2];
    MSIX_CHECK(msix_counts(ctx, before));
    MSIX_CHECK(msix_read(ctx, 0));
    return msix_quiet(ctx, before, 100);
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    (void)vr;
    return msix_run(dev, 1, check);
}

REGISTER_TEST_REQUIRES(S0099, VIRTIO_PCI_DEVICE_BLK, test,
                       "Flags 1 suppresses interrupts without EVENT_IDX",
                       VIRTIO_SPEC_V1_3, "2.7.7.2",
                       1ULL << VIRTIO_F_VERSION_1, 1);
