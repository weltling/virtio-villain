/* SPDX-License-Identifier: Apache-2.0 */
/*
 * E0037: flushed pmem data survives reset without SHMEM_REGION.
 *
 * Spec 1.4 5.19.5.1 and 5.19.7.1: discover the range through config.
 * Writes completed before a successful FLUSH must survive device reset.
 */
#include <errno.h>

#include "villain/pmem_helpers.h"

#define PMEM_PATTERN_BYTES 64

static test_result_t pmem_copy_pattern(int fd, uint64_t start,
                                      uint8_t *bytes, int write)
{
    uint64_t page_base = start & ~((uint64_t)PAGE_SIZE - 1);
    size_t offset = start - page_base;
    size_t length = offset + PMEM_PATTERN_BYTES;
    off_t file_offset = (off_t)page_base;

    if (file_offset < 0 || (uint64_t)file_offset != page_base)
        TFAIL("pmem address cannot be represented as a mapping offset");
    void *mapping = mmap(NULL, length, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, file_offset);
    if (mapping == MAP_FAILED)
        TFAIL("cannot map pmem range: %s", strerror(errno));
    volatile uint8_t *memory = (volatile uint8_t *)mapping + offset;
    for (unsigned i = 0; i < PMEM_PATTERN_BYTES; i++) {
        if (write)
            rig_mmio_write8(memory + i, bytes[i]);
        else
            bytes[i] = rig_mmio_read8(memory + i);
    }
    __sync_synchronize();
    if (munmap(mapping, length) < 0)
        TFAIL("cannot unmap pmem range: %s", strerror(errno));
    return TEST_PASS;
}

static test_result_t pmem_check_reset_data(struct virtio_dev *dev,
                                          struct vring *vr, int fd,
                                          const struct pmem_config *before,
                                          const uint8_t *pattern)
{
    struct pmem_config after;
    uint8_t observed[PMEM_PATTERN_BYTES];

    VV_TRY(pmem_flush(dev, vr));
    if (virtio_pci_init(dev) < 0)
        TFAIL("pmem negotiation failed after flushing and resetting");
    VV_TRY(pmem_read_config_range(dev, &after));
    if (after.start != before->start || after.size != before->size)
        TFAIL("pmem config range changed after flushing and resetting");

    VV_TRY(pmem_copy_pattern(fd, after.start, observed, 0));
    for (unsigned i = 0; i < PMEM_PATTERN_BYTES; i++) {
        if (observed[i] != pattern[i])
            TFAIL("pmem byte %u is 0x%02x after reset, expected 0x%02x",
                  i, observed[i], pattern[i]);
    }
    return TEST_PASS;
}

static test_result_t pmem_restore_data(struct virtio_dev *dev, int fd,
                                      const struct pmem_config *before,
                                      uint8_t *saved)
{
    struct pmem_config after;
    struct vring vr;

    if (virtio_pci_init(dev) < 0)
        TFAIL("cannot reinitialize pmem to restore original data");
    VV_TRY(pmem_read_config_range(dev, &after));
    if (after.start != before->start || after.size != before->size)
        TFAIL("cannot restore data because the pmem config range changed");
    VV_TRY(pmem_start_queue(dev, &vr));
    VV_TRY(pmem_copy_pattern(fd, after.start, saved, 1));
    return pmem_flush(dev, &vr);
}

static test_result_t test_pmem_fallback_persistence(struct virtio_dev *dev)
{
    struct pmem_config range;
    struct vring vr;
    uint8_t saved[PMEM_PATTERN_BYTES], pattern[PMEM_PATTERN_BYTES];
    test_result_t result, restored;

    if (virtio_pci_init(dev) < 0)
        TFAIL("device did not accept negotiation without SHMEM_REGION");
    VV_TRY(pmem_read_config_range(dev, &range));
    if (range.size < PMEM_PATTERN_BYTES)
        TSKIP("pmem range is too small for the persistence pattern");
    VV_TRY(pmem_start_queue(dev, &vr));

    /* Uncached mappings avoid hiding device data loss behind CPU caches. */
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0)
        TSKIP("cannot open /dev/mem: %s", strerror(errno));
    result = pmem_copy_pattern(fd, range.start, saved, 0);
    if (result == TEST_PASS) {
        for (unsigned i = 0; i < PMEM_PATTERN_BYTES; i++)
            pattern[i] = saved[i] ^ (uint8_t)(i + 1);
        result = pmem_copy_pattern(fd, range.start, pattern, 1);
        if (result == TEST_PASS)
            result = pmem_check_reset_data(dev, &vr, fd, &range, pattern);

        restored = pmem_restore_data(dev, fd, &range, saved);
        if (restored != TEST_PASS) {
            printf("vv-fail: could not restore and flush original pmem data\n");
            result = TEST_FAIL;
        }
    }
    if (close(fd) < 0)
        TFAIL("cannot close /dev/mem: %s", strerror(errno));
    return result;
}

REGISTER_TEST_DEV(E0037, VIRTIO_PCI_DEVICE_PMEM,
                  test_pmem_fallback_persistence,
                  "pmem fallback FLUSH data survives device reset",
                  VIRTIO_SPEC_V1_4, "5.19.7.1");
