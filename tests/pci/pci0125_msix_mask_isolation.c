/* SPDX-License-Identifier: Apache-2.0 */
#include "villain/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    MSIX_CHECK(msix_activate(ctx, 0, 1));
    for (unsigned masked = 0; masked < 2; masked++) {
        unsigned live = 1 - masked;
        MSIX_CHECK(msix_vector_mask(ctx, masked, 1));
        MSIX_CHECK(msix_vector_mask(ctx, live, 0));
        uint64_t before[2];
        MSIX_CHECK(msix_counts(ctx, before));
        MSIX_CHECK(msix_read(ctx, masked));
        MSIX_CHECK(msix_pending(ctx, 1u << masked));
        MSIX_CHECK(msix_expect(ctx, before, 0));
        MSIX_CHECK(msix_read(ctx, live));
        MSIX_CHECK(msix_expect(ctx, before, 1u << live));
        MSIX_CHECK(msix_pending(ctx, 1u << masked));
        MSIX_CHECK(msix_counts(ctx, before));
        MSIX_CHECK(msix_vector_mask(ctx, masked, 0));
        MSIX_CHECK(msix_expect(ctx, before, 1u << masked));
        MSIX_CHECK(msix_pending(ctx, 0));
    }
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    (void)vr;
    return msix_run(dev, 2, check);
}

REGISTER_TEST_REQUIRES(PCI0125, VIRTIO_PCI_DEVICE_BLK, test,
                       "MSI-X vector masks isolate delivery without stopping I/O",
                       VIRTIO_SPEC_V1_2, "4.1.5.1.2",
                       (1ULL << VIRTIO_F_VERSION_1) | (1ULL << VIRTIO_BLK_F_MQ), 2);
