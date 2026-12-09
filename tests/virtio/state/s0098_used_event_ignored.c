/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0098: Without EVENT_IDX the device ignores used_event.
 *
 * Spec 2.7.7.2: if VIRTIO_F_EVENT_IDX is not negotiated, the device
 * MUST ignore used_event and MUST send a notification after using a
 * buffer while flags is 0. Set used_event far ahead and require an
 * MSI-X interrupt for every completed read.
 */
#include "virtio/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    struct vring *vr = &ctx->queue[0];
    MSIX_CHECK(msix_activate(ctx, 0, 0));
    MSIX_CHECK(msix_vector_mask(ctx, 0, 0));
    for (unsigned i = 0; i < 3; i++) {
        vr->avail->flags = 0;
        vr->avail->ring[vr->size] = (uint16_t)(ctx->completed[0] + 100);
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
    return msix_run(dev, 1, check);
}

REGISTER_TEST_REQUIRES(S0098, VIRTIO_PCI_DEVICE_BLK, test,
                       "Device ignores used_event without EVENT_IDX",
                       VIRTIO_SPEC_V1_3, "2.7.7.2",
                       1ULL << VIRTIO_F_VERSION_1, 1);
