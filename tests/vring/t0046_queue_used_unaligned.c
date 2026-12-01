/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0046: queue_used_unaligned
 *
 * Set queue_used to an address not aligned to 4 bytes.
 */
#include "villain/virtio_test.h"

static test_result_t test_queue_used_unaligned(struct virtio_dev *dev)
{
    virtio_pci_reset(dev);

    dev->common->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    dev->common->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();
    dev->common->driver_feature_select = 0;
    dev->common->driver_feature = 0;
    dev->common->driver_feature_select = 1;
    dev->common->driver_feature = virtio_pci_base_features_hi(dev);
    dev->common->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();

    void *page = rig_alloc_pages(1);
    uint64_t phys = rig_virt_to_phys(page);

    dev->common->queue_select = 0;
    __sync_synchronize();
    dev->common->queue_size = 16;
    virtio_store64(&dev->common->queue_desc, phys);
    virtio_store64(&dev->common->queue_avail, phys + 256);
    /* Set used to address with 2-byte alignment (not 4) */
    virtio_store64(&dev->common->queue_used, phys + 514);
    dev->common->queue_enable = 1;
    __sync_synchronize();

    dev->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();
    virtio_pci_kick(dev, 0);
    usleep(200000);

    virtio_pci_reset(dev);

    if (virtio_pci_init(dev) < 0) {
        rig_log("unaligned queue_used made device unresponsive");
        TFAIL("!(dev->common->device_status & VIRTIO_STATUS_FEATURES_OK)");
    }

    return TEST_PASS;
}

REGISTER_TEST_DEV(T0046, VIRTIO_PCI_DEVICE_BLK, test_queue_used_unaligned,
                  "queue_used address not 4-byte aligned",
                  VIRTIO_SPEC_V1_2, "2.7");
