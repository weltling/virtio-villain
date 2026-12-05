/* SPDX-License-Identifier: Apache-2.0 */
/* S0065: Queue 1 retains progress while queue 0 is reset. */
#include "virtio/blk_reset_helpers.h"

static test_result_t test_ring_reset_other_active(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_RING_RESET))
        TSKIP("RING_RESET unavailable");
    if (dev->common->num_queues < 2 || vr->size < 4)
        TSKIP("queue isolation requires two block queues");
    dev->common->queue_select = 1;
    __sync_synchronize();
    if (dev->common->queue_size < 4)
        TSKIP("second block queue requires four descriptors");
    if (virtio_pci_queue_reset(dev, 1) < 0)
        TFAIL("second block queue did not reset during setup");
    struct vring vr1;
    vring_alloc(&vr1, 4);
    vring_attach(dev, &vr1, 1);

    struct vv_host_sync reset = {0}, active = {0};
    VV_TRY(vv_host_sync_use(&reset, dev, NULL, vr));
    VV_TRY(vv_host_sync_use(&active, dev, NULL, &vr1));
    VV_TRY(vv_host_sync_read(&reset, 1));
    uint8_t before[512];
    memcpy(before, reset.data, sizeof(before));
    VV_TRY(vv_host_sync_read(&active, 1));
    if (memcmp(before, active.data, sizeof(before)))
        TFAIL("block queues returned different sector data");

    vv_host_sync_submit(&reset, 1);
    vv_host_sync_submit(&active, 1);
    if (virtio_pci_queue_reset(dev, vr->queue) < 0)
        TFAIL("first block queue did not reset");
    blk_reset_poison(&reset);
    VV_TRY(vv_host_sync_complete(&active));
    if (memcmp(before, active.data, sizeof(before)))
        TFAIL("pending queue 1 data changed across queue 0 reset");
    VV_TRY(vv_host_sync_read(&active, 1));
    if (memcmp(before, active.data, sizeof(before)))
        TFAIL("queue 1 data changed after queue 0 reset");
    dev->common->queue_select = 1;
    __sync_synchronize();
    if (dev->common->queue_enable != 1)
        TFAIL("queue 0 reset disabled queue 1");
    return blk_reset_observe(&reset);
}

REGISTER_TEST_REQUIRES(S0065, VIRTIO_PCI_DEVICE_BLK, test_ring_reset_other_active,
                       "queue 1 I/O progresses across queue 0 reset",
                       VIRTIO_SPEC_V1_3, "2.6.1",
                       1ULL << VIRTIO_F_RING_RESET, 2);
