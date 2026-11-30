/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0036: pmem discovery mode can change across repeated device resets.
 *
 * Spec 1.4 3.1 and 5.19.5.1: reset permits fresh feature negotiation.
 * Alternate discovery modes and verify a FLUSH succeeds in each mode.
 */
#include "villain/pmem_helpers.h"

static test_result_t test_pmem_discovery_reset(struct virtio_dev *dev)
{
    struct pmem_config expected = {0};

    if (!virtio_pci_feature_offered(dev, VIRTIO_PMEM_F_SHMEM_REGION))
        TSKIP("pmem does not offer SHMEM_REGION");

    for (unsigned i = 0; i < 6; i++) {
        int shared = (i % 2) == 0;
        unsigned __int128 features = shared ?
            VV_FEATURE_BIT(VIRTIO_PMEM_F_SHMEM_REGION) : 0;
        struct pmem_config range;
        struct vring vr;

        printf("pmem reset round %u with SHMEM_REGION %s\n",
               i + 1, shared ? "enabled" : "disabled");
        if (virtio_pci_init_features(dev, features) < 0)
            TFAIL("pmem negotiation failed in reset round %u", i + 1);
        if (shared)
            VV_TRY(pmem_read_shmem_range(dev, &range));
        else
            VV_TRY(pmem_read_config_range(dev, &range));
        if (i == 0)
            expected = range;
        else if (range.start != expected.start || range.size != expected.size)
            TFAIL("pmem range changed in reset round %u", i + 1);

        VV_TRY(pmem_start_queue(dev, &vr));
        VV_TRY(pmem_flush(dev, &vr));
    }
    return TEST_PASS;
}

REGISTER_TEST_DEV_REQUIRES(E0036, VIRTIO_PCI_DEVICE_PMEM,
                          test_pmem_discovery_reset,
                          "pmem discovery mode changes across resets",
                          VIRTIO_SPEC_V1_4, "5.19.5.1",
                          VV_FEATURE_BIT(VIRTIO_PMEM_F_SHMEM_REGION), 0);
