/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0356: A read only device refuses writes and leaves the image intact.
 *
 * Spec 5.2.6.2: a device MUST set the status byte to
 * VIRTIO_BLK_S_IOERR for a write request if VIRTIO_BLK_F_RO is offered
 * and MUST NOT write any data. The host seeds a pattern, the guest
 * writes different data, and the host image hash must still match the
 * seeded pattern.
 */
#include "virtio/blk_data_helpers.h"

#define SEED 0x5356b000u

static test_result_t check(struct vv_host_sync *sync)
{
    puts("vv-b0356-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-b0356-seeded", NULL, NULL));
    uint8_t *data = rig_alloc_pages(BLK_DATA_BYTES / PAGE_SIZE);
    blk_data_pattern(data, BLK_DATA_SECTOR, BLK_DATA_BYTES, ~SEED);
    struct blk_segment segments[2];
    blk_data_split(segments, data, BLK_DATA_BYTES, 2, 0);
    uint8_t status;
    VV_TRY(blk_data_submit(sync, VIRTIO_BLK_T_OUT, BLK_DATA_SECTOR, segments,
                           2, 0, &status));
    if (status != VIRTIO_BLK_S_IOERR)
        TFAIL("write to a read only device returned status %u, expected "
              "IOERR", status);
    uint64_t hash;
    VV_TRY(blk_data_host_hash(sync, "vv-b0356-written", "vv-b0356-image:",
                              &hash));
    blk_data_pattern(data, BLK_DATA_SECTOR, BLK_DATA_BYTES, SEED);
    uint64_t expected = blk_data_hash(data, BLK_DATA_BYTES);
    if (hash != expected)
        TFAIL("host image hash %016llx after the refused write, expected "
              "%016llx", (unsigned long long)hash,
              (unsigned long long)expected);
    return TEST_PASS;
}

static test_result_t test_blk_read_only(struct virtio_dev *dev,
                                        struct vring *ring)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_BLK_F_RO))
        return TEST_SKIP;
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_use(&sync, dev, NULL, ring);
    if (result == TEST_PASS)
        result = check(&sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST(B0356, VIRTIO_PCI_DEVICE_BLK, test_blk_read_only,
              "Read only device refuses writes and keeps the image",
              VIRTIO_SPEC_V1_3, "5.2.6.2");
