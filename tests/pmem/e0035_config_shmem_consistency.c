/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0035: pmem range agrees between shared memory and config discovery.
 *
 * Spec 1.4 5.19.5.1: SHMEM_REGION selects whether the device reports its
 * persistent memory range through shared memory region 0 or config.
 */
#include "villain/pmem_helpers.h"

static test_result_t test_pmem_range_consistency(struct virtio_dev *dev)
{
    struct pmem_config shared, config;

    if (!virtio_pci_feature_offered(dev, VIRTIO_PMEM_F_SHMEM_REGION))
        TSKIP("pmem does not offer SHMEM_REGION");
    if (virtio_pci_init_features(dev,
            VV_FEATURE_BIT(VIRTIO_PMEM_F_SHMEM_REGION)) < 0)
        TFAIL("device did not accept negotiation with SHMEM_REGION");
    VV_TRY(pmem_read_shmem_range(dev, &shared));

    if (virtio_pci_init(dev) < 0)
        TFAIL("device did not accept negotiation without SHMEM_REGION");
    VV_TRY(pmem_read_config_range(dev, &config));
    if (config.start != shared.start || config.size != shared.size)
        TFAIL("pmem config range differs from shared memory region 0");
    return TEST_PASS;
}

REGISTER_TEST_DEV_REQUIRES(E0035, VIRTIO_PCI_DEVICE_PMEM,
                          test_pmem_range_consistency,
                          "pmem config and shared memory ranges agree",
                          VIRTIO_SPEC_V1_4, "5.19.5.1",
                          VV_FEATURE_BIT(VIRTIO_PMEM_F_SHMEM_REGION), 0);
