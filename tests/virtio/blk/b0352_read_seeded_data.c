/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0352: Reads return the data the host wrote to the disk image.
 *
 * Spec 5.2.6: VIRTIO_BLK_T_IN reads sectors into the writable data
 * buffers. The host seeds a pattern into the raw image. The guest
 * reads it with two segments, eight segments and an indirect table
 * of four segments, and every read must match the pattern.
 */
#include "virtio/blk_data_helpers.h"

#define SEED 0x5352b000u

static test_result_t read_layout(struct vv_host_sync *sync,
                                 const uint8_t *expected, unsigned count,
                                 int indirect)
{
    uint8_t *data = rig_alloc_pages(BLK_DATA_BYTES / PAGE_SIZE);
    memset(data, 0x5a, BLK_DATA_BYTES);
    struct blk_segment segments[BLK_DATA_SECTORS];
    blk_data_split(segments, data, BLK_DATA_BYTES, count, VRING_DESC_F_WRITE);
    uint8_t status;
    VV_TRY(blk_data_submit(sync, VIRTIO_BLK_T_IN, BLK_DATA_SECTOR, segments,
                           count, indirect, &status));
    if (status != VIRTIO_BLK_S_OK)
        TFAIL("read with %u segments returned status %u", count, status);
    for (size_t i = 0; i < BLK_DATA_BYTES; i++)
        if (data[i] != expected[i])
            TFAIL("read with %u segments%s differs at byte %zu: 0x%02x, "
                  "expected 0x%02x", count, indirect ? " indirect" : "",
                  i, data[i], expected[i]);
    return TEST_PASS;
}

static test_result_t check(struct vv_host_sync *sync)
{
    puts("vv-b0352-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-b0352-seeded", NULL, NULL));
    uint8_t *expected = rig_alloc_pages(BLK_DATA_BYTES / PAGE_SIZE);
    blk_data_pattern(expected, BLK_DATA_SECTOR, BLK_DATA_BYTES, SEED);
    VV_TRY(read_layout(sync, expected, 2, 0));
    VV_TRY(read_layout(sync, expected, 8, 0));
    return read_layout(sync, expected, 4, 1);
}

static test_result_t test_blk_read_seeded(struct virtio_dev *dev,
                                          struct vring *ring)
{
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_use(&sync, dev, NULL, ring);
    if (result == TEST_PASS)
        result = check(&sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_REQUIRES(B0352, VIRTIO_PCI_DEVICE_BLK, test_blk_read_seeded,
                       "Reads return the data the host wrote to the image",
                       VIRTIO_SPEC_V1_3, "5.2.6",
                       1ULL << VIRTIO_F_INDIRECT_DESC, 0);
