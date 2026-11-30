/* SPDX-License-Identifier: Apache-2.0 */
#include "villain/msix_helpers.h"

static test_result_t check(struct msix_test *ctx)
{
    MSIX_CHECK(msix_activate(ctx, 0, 0));
    for (unsigned q = 0; q < 2; q++) {
        MSIX_CHECK(msix_vector_mask(ctx, 0, 1));
        uint64_t before[2];
        MSIX_CHECK(msix_counts(ctx, before));
        MSIX_CHECK(msix_read(ctx, q));
        MSIX_CHECK(msix_pending(ctx, 1));
        MSIX_CHECK(msix_expect(ctx, before, 0));
        MSIX_CHECK(msix_vector_mask(ctx, 0, 0));
        MSIX_CHECK(msix_expect(ctx, before, 1));
        MSIX_CHECK(msix_pending(ctx, 0));
    }
    return TEST_PASS;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    (void)vr;
    return msix_run(dev, 2, check);
}

REGISTER_TEST_REQUIRES(PCI0124, VIRTIO_PCI_DEVICE_BLK, test,
                       "two queues independently notify one shared MSI-X vector",
                       VIRTIO_SPEC_V1_2, "4.1.5.1.2.1",
                       (1ULL << VIRTIO_F_VERSION_1) | (1ULL << VIRTIO_BLK_F_MQ), 2);
