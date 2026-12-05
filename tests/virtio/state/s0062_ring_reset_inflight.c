/* SPDX-License-Identifier: Apache-2.0 */
/* S0062: Reclaimed queue resources remain untouched after ring reset. */
#include "virtio/blk_reset_helpers.h"

static test_result_t test_ring_reset_inflight(struct virtio_dev *dev,
                                              struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET))
        TSKIP("RING_RESET unavailable");
    if (vr->size < 4)
        TSKIP("block reset requires four descriptors");
    struct vv_host_sync old = {0};
    VV_TRY(vv_host_sync_use(&old, dev, NULL, vr));
    VV_TRY(vv_host_sync_read(&old, 1));
    uint8_t before[512];
    memcpy(before, old.data, sizeof(before));

    vv_host_sync_submit(&old, 1);
    if (virtio_pci_queue_reset(dev, vr->queue) < 0)
        TFAIL("submitted block queue did not reset");
    blk_reset_poison(&old);

    struct vring fresh;
    vring_alloc(&fresh, 4);
    vring_attach(dev, &fresh, vr->queue);
    struct vv_host_sync next = {0};
    VV_TRY(vv_host_sync_use(&next, dev, NULL, &fresh));
    VV_TRY(vv_host_sync_read(&next, 1));
    if (memcmp(before, next.data, sizeof(before)))
        TFAIL("block data changed after queue re-enable");
    return blk_reset_observe(&old);
}

REGISTER_TEST_REQUIRES(S0062, VIRTIO_PCI_DEVICE_BLK, test_ring_reset_inflight,
                       "ring reset quiesces old buffers and permits fresh I/O",
                       VIRTIO_SPEC_V1_3, "2.6.1",
                       1ULL << VIRTIO_F_RING_RESET, 1);
