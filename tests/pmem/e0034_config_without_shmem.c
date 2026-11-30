/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0034: pmem config range without VIRTIO_PMEM_F_SHMEM_REGION.
 *
 * Spec 1.4 5.19.5.1: when SHMEM_REGION is not negotiated, the device
 * MUST set start to the absolute address and size to the range size
 * in bytes, even if a shared memory capability is present.
 */
#include "villain/pmem_helpers.h"

static test_result_t test_pmem_config_without_shmem(struct virtio_dev *dev)
{
    struct pmem_config range;

    if (virtio_pci_init(dev) < 0)
        TFAIL("device did not accept negotiation without SHMEM_REGION");

    return pmem_read_config_range(dev, &range);
}

REGISTER_TEST_DEV(E0034, VIRTIO_PCI_DEVICE_PMEM,
                  test_pmem_config_without_shmem,
                  "pmem config range without SHMEM_REGION",
                  VIRTIO_SPEC_V1_4, "5.19.5.1");
