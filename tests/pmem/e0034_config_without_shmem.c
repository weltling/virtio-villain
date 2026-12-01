/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0034: pmem config range without VIRTIO_PMEM_F_SHMEM_REGION.
 *
 * Spec 1.4 5.19.5.1: when SHMEM_REGION is not negotiated, the device
 * MUST set start to the absolute address and size to the range size
 * in bytes, even if a shared memory capability is present.
 */
#include "lib/virtio_test.h"

static test_result_t test_pmem_config_without_shmem(struct virtio_dev *dev)
{
    uint64_t start, size;
    uint8_t generation;
    int stable = 0;

    if (virtio_pci_init(dev) < 0)
        TFAIL("device did not accept negotiation without SHMEM_REGION");

    if (!dev->device_cfg ||
        dev->device_cfg_length < sizeof(struct pmem_config))
        TFAIL("pmem config range is missing without SHMEM_REGION");

    volatile struct pmem_config *cfg = dev->device_cfg;
    for (int i = 0; i < 100; i++) {
        generation = vv_mmio_read8(&dev->common->config_generation);
        start = virtio_load64(&cfg->start);
        size = virtio_load64(&cfg->size);
        if (generation == vv_mmio_read8(&dev->common->config_generation)) {
            stable = 1;
            break;
        }
    }
    if (!stable)
        TFAIL("pmem config range did not stabilize");

    printf("pmem without SHMEM_REGION: start=0x%llx size=0x%llx\n",
           (unsigned long long)start, (unsigned long long)size);

    if (size == 0)
        TFAIL("pmem config size is zero without SHMEM_REGION");
    if (start > UINT64_MAX - (size - 1))
        TFAIL("pmem config range overflows the physical address space");

    return TEST_PASS;
}

REGISTER_TEST_DEV(E0034, VIRTIO_PCI_DEVICE_PMEM,
                  test_pmem_config_without_shmem,
                  "pmem config range without SHMEM_REGION",
                  VIRTIO_SPEC_V1_4, "5.19.5.1");
