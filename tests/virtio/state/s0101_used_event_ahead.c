/* SPDX-License-Identifier: Apache-2.0 */
/*
 * S0101: With EVENT_IDX only the used_event completion interrupts.
 *
 * Spec 2.7.7.2: with VIRTIO_F_EVENT_IDX negotiated, the device MUST
 * send a notification when the used index that placed the buffer
 * equals used_event and otherwise SHOULD NOT. Set used_event two
 * ahead and complete three reads. A missing interrupt on the third is
 * FAIL. An interrupt on the first two is REJECT.
 */
#include "virtio/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    struct vring *vr = &ctx->queue[0];
    MSIX_CHECK(msix_activate(ctx, 0, 0));
    MSIX_CHECK(msix_vector_mask(ctx, 0, 0));
    vr->avail->flags = 0;
    vr->avail->ring[vr->size] = (uint16_t)(ctx->completed[0] + 2);
    __sync_synchronize();
    test_result_t early = TEST_PASS;
    uint64_t before[2];
    for (unsigned i = 0; i < 2; i++) {
        MSIX_CHECK(msix_counts(ctx, before));
        MSIX_CHECK(msix_read(ctx, 0));
        if (early == TEST_PASS)
            early = msix_quiet(ctx, before, 100);
        if (early == TEST_FAIL || early == TEST_WEDGED)
            return early;
    }
    MSIX_CHECK(msix_counts(ctx, before));
    MSIX_CHECK(msix_read(ctx, 0));
    MSIX_CHECK(msix_expect(ctx, before, 1));
    return early;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    (void)vr;
    return msix_run_features(dev, 1, 1ULL << VIRTIO_F_EVENT_IDX, check);
}

REGISTER_TEST_REQUIRES(S0101, VIRTIO_PCI_DEVICE_BLK, test,
                       "EVENT_IDX interrupts only at used_event",
                       VIRTIO_SPEC_V1_3, "2.7.7.2",
                       (1ULL << VIRTIO_F_VERSION_1) |
                       (1ULL << VIRTIO_F_EVENT_IDX), 1);
