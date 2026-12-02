/* SPDX-License-Identifier: Apache-2.0 */
/* B0204: Verify block data across an acknowledged host pause. */
#include "virtio/blk_mmio_helpers.h"
#include "virtio/host_sync.h"

static test_result_t pause_reads(struct vv_host_sync *sync, int mmio)
{
    uint8_t before[512];
    VV_TRY(vv_host_sync_read(sync, 1));
    memcpy(before, sync->data, sizeof(before));
    if (mmio)
        puts("vv-mmio-ready");
    puts("vv-b0204-before-pause");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-b0204-resumed", NULL, NULL));
    VV_TRY(vv_host_sync_read(sync, 1));
    if (memcmp(before, sync->data, sizeof(before)))
        TFAIL("block data changed across pause");
    return TEST_PASS;
}

static test_result_t test_blk_pause_resume(struct virtio_dev *dev,
                                           struct vring *ring)
{
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_use(&sync, dev, NULL, ring);
    if (result == TEST_PASS)
        result = pause_reads(&sync, 0);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

static test_result_t test_blk_pause_mmio(struct virtio_mmio_dev *dev)
{
    struct vring ring;
    struct vv_host_sync sync = {0};
    test_result_t result = blk_mmio_attach(dev, &ring);
    if (result == TEST_PASS)
        result = vv_host_sync_use(&sync, NULL, dev, &ring);
    if (result == TEST_PASS)
        result = pause_reads(&sync, 1);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST(B0204, VIRTIO_PCI_DEVICE_BLK, test_blk_pause_resume,
              "Block data survives an acknowledged pause and resume",
              VIRTIO_SPEC_V1_2, "2.6");

REGISTER_MMIO_VARIANT(B0204, 2, test_blk_pause_mmio);
