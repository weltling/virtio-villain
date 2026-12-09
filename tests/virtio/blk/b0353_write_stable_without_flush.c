/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0353: A completed write reaches the image when FLUSH is offered but
 * not negotiated.
 *
 * Spec 5.2.6.2: a write is stable once completed if neither
 * VIRTIO_BLK_F_CONFIG_WCE nor VIRTIO_BLK_F_FLUSH was negotiated but
 * VIRTIO_BLK_F_FLUSH was offered, and a device backed by persistent
 * storage MUST commit stable writes before reporting completion. Write
 * a pattern with four segments, then compare the host image hash.
 */
#include "virtio/blk_data_helpers.h"

#define SEED 0x5353b000u

static test_result_t check(struct vv_host_sync *sync)
{
    uint8_t *data = rig_alloc_pages(BLK_DATA_BYTES / PAGE_SIZE);
    blk_data_pattern(data, BLK_DATA_SECTOR, BLK_DATA_BYTES, SEED);
    struct blk_segment segments[4];
    blk_data_split(segments, data, BLK_DATA_BYTES, 4, 0);
    uint8_t status;
    VV_TRY(blk_data_submit(sync, VIRTIO_BLK_T_OUT, BLK_DATA_SECTOR, segments,
                           4, 0, &status));
    if (status != VIRTIO_BLK_S_OK)
        TFAIL("write returned status %u", status);
    uint64_t hash;
    VV_TRY(blk_data_host_hash(sync, "vv-b0353-written", "vv-b0353-image:",
                              &hash));
    uint64_t expected = blk_data_hash(data, BLK_DATA_BYTES);
    if (hash != expected)
        TFAIL("host image hash %016llx, expected %016llx",
              (unsigned long long)hash, (unsigned long long)expected);
    return TEST_PASS;
}

static test_result_t test_blk_write_stable(struct virtio_dev *dev,
                                           struct vring *ring)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_BLK_F_FLUSH))
        return TEST_SKIP;
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_use(&sync, dev, NULL, ring);
    if (result == TEST_PASS)
        result = check(&sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST(B0353, VIRTIO_PCI_DEVICE_BLK, test_blk_write_stable,
              "Completed write reaches the image without FLUSH negotiated",
              VIRTIO_SPEC_V1_3, "5.2.6.2");
