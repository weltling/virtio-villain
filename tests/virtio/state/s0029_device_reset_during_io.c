/* SPDX-License-Identifier: Apache-2.0 */
/* S0029: Device reset quiesces submitted I/O and permits fresh requests. */
#include "virtio/blk_reset_helpers.h"

static test_result_t test_device_reset_during_io(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    if (vr->size < 4)
        TSKIP("block reset requires four descriptors");
    struct vv_host_sync old = {0};
    VV_TRY(vv_host_sync_use(&old, dev, NULL, vr));
    VV_TRY(vv_host_sync_read(&old, 1));
    uint8_t before[512];
    memcpy(before, old.data, sizeof(before));

    vv_host_sync_submit(&old, 1);
    virtio_pci_reset(dev);
    if (dev->common->device_status != 0)
        TFAIL("device reset did not complete");
    blk_reset_poison(&old);
    if (virtio_pci_init(dev) < 0)
        TFAIL("device did not reinitialize after reset");

    struct vring fresh;
    vring_alloc(&fresh, 4);
    vring_attach(dev, &fresh, vr->queue);
    dev->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();
    struct vv_host_sync next = {0};
    VV_TRY(vv_host_sync_use(&next, dev, NULL, &fresh));
    VV_TRY(vv_host_sync_read(&next, 1));
    if (memcmp(before, next.data, sizeof(before)))
        TFAIL("block data changed after device reset");
    return blk_reset_observe(&old);
}

REGISTER_TEST(S0029, VIRTIO_PCI_DEVICE_BLK, test_device_reset_during_io,
              "device reset quiesces old buffers and permits fresh I/O",
              VIRTIO_SPEC_V1_2, "2.1.2");
