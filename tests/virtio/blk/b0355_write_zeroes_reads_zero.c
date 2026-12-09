/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0355: Reads return zeroes after WRITE_ZEROES with and without unmap.
 *
 * Spec 5.2.6.2: after a write zeroes command is completed, reads of
 * the specified sectors MUST return zeroes, independent of whether
 * unmap was set or clear. The host seeds a pattern, the guest zeroes
 * the first half without unmap and the second half with unmap, then
 * reads the whole area.
 */
#include "virtio/blk_data_helpers.h"

static test_result_t zero(struct vv_host_sync *sync, uint64_t sector,
                          uint32_t sectors, uint32_t flags)
{
    struct virtio_blk_discard_write_zeroes *range = rig_alloc_pages(1);
    range->sector = sector;
    range->num_sectors = sectors;
    range->flags = flags;
    struct blk_segment segment = { range, sizeof(*range), 0 };
    uint8_t status;
    VV_TRY(blk_data_submit(sync, VIRTIO_BLK_T_WRITE_ZEROES, 0, &segment, 1,
                           0, &status));
    if (status != VIRTIO_BLK_S_OK)
        TFAIL("write zeroes with flags %u returned status %u", flags, status);
    return TEST_PASS;
}

static test_result_t check(struct vv_host_sync *sync)
{
    struct virtio_dev *dev = sync->device;
    if (!dev->device_cfg || dev->device_cfg_length < 56)
        TSKIP("write zeroes limits are not in the configuration");
    uint32_t limit = rig_mmio_read32((volatile uint8_t *)dev->device_cfg + 48);
    if (limit < BLK_DATA_SECTORS / 2)
        TSKIP("max_write_zeroes_sectors %u is below %u", limit,
              BLK_DATA_SECTORS / 2);
    puts("vv-b0355-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-b0355-seeded", NULL, NULL));
    VV_TRY(zero(sync, BLK_DATA_SECTOR, BLK_DATA_SECTORS / 2, 0));
    VV_TRY(zero(sync, BLK_DATA_SECTOR + BLK_DATA_SECTORS / 2,
                BLK_DATA_SECTORS / 2, 1));
    uint8_t *data = rig_alloc_pages(BLK_DATA_BYTES / PAGE_SIZE);
    memset(data, 0x5a, BLK_DATA_BYTES);
    struct blk_segment segments[2];
    blk_data_split(segments, data, BLK_DATA_BYTES, 2, VRING_DESC_F_WRITE);
    uint8_t status;
    VV_TRY(blk_data_submit(sync, VIRTIO_BLK_T_IN, BLK_DATA_SECTOR, segments,
                           2, 0, &status));
    if (status != VIRTIO_BLK_S_OK)
        TFAIL("read returned status %u", status);
    for (size_t i = 0; i < BLK_DATA_BYTES; i++)
        if (data[i])
            TFAIL("byte %zu reads 0x%02x after write zeroes with unmap %d",
                  i, data[i], i >= BLK_DATA_BYTES / 2);
    return TEST_PASS;
}

static test_result_t test_blk_write_zeroes(struct virtio_dev *dev,
                                           struct vring *ring)
{
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_use(&sync, dev, NULL, ring);
    if (result == TEST_PASS)
        result = check(&sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_REQUIRES(B0355, VIRTIO_PCI_DEVICE_BLK, test_blk_write_zeroes,
                       "Reads return zeroes after WRITE_ZEROES",
                       VIRTIO_SPEC_V1_3, "5.2.6.2",
                       1ULL << VIRTIO_BLK_F_WRITE_ZEROES, 0);
