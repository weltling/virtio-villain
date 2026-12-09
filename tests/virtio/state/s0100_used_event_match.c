/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0100: With EVENT_IDX a matching used_event interrupts.
 *
 * Spec 2.7.7.2: if VIRTIO_F_EVENT_IDX is negotiated, the device MUST
 * ignore the lower bit of flags and MUST send a notification when the
 * used index that placed the buffer equals used_event. Set flags to 1
 * and used_event to the next index, and require an MSI-X interrupt
 * for every completed read.
 */
#include "virtio/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    struct vring *vr = &ctx->queue[0];
    MSIX_CHECK(msix_activate(ctx, 0, 0));
    MSIX_CHECK(msix_vector_mask(ctx, 0, 0));
    for (unsigned i = 0; i < 3; i++) {
        vr->avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
        vr->avail->ring[vr->size] = ctx->completed[0];
        __sync_synchronize();
        uint64_t before[2];
        MSIX_CHECK(msix_counts(ctx, before));
        MSIX_CHECK(msix_read(ctx, 0));
        MSIX_CHECK(msix_expect(ctx, before, 1));
    }
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    (void)vr;
    return msix_run_features(dev, 1, 1ULL << VIRTIO_F_EVENT_IDX, check);
}

REGISTER_TEST_REQUIRES(S0100, VIRTIO_PCI_DEVICE_BLK, test,
                       "EVENT_IDX interrupts when used_event matches",
                       VIRTIO_SPEC_V1_3, "2.7.7.2",
                       (1ULL << VIRTIO_F_VERSION_1) |
                       (1ULL << VIRTIO_F_EVENT_IDX), 1);
