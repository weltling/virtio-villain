/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0086: Set descriptor table address to a non-16-byte aligned address.
 *
 * Spec 2.7.5.1 requires the descriptor table to be 16-byte aligned.
 * We configure queue_desc with a misaligned physical address, then
 * submit a request to see if the device rejects or crashes.
 */
#include "villain/virtio_test.h"

static test_result_t test_desc_table_unaligned(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    /* Reset */
    virtio_pci_reset(dev);

    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    __sync_synchronize();
    cfg->driver_feature_select = 0;
    cfg->driver_feature = 0;
    cfg->driver_feature_select = 1;
    cfg->driver_feature = virtio_pci_base_features_hi(dev);
    cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();
    usleep(5000);

    if (!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK))
        return TEST_SKIP;

    /* Allocate pages for queue structures */
    void *page = rig_alloc_pages(4);
    uint64_t phys = rig_virt_to_phys(page);

    cfg->queue_select = 0;
    __sync_synchronize();
    cfg->queue_size = 16;

    /* Set desc table to misaligned address (offset +7, not 16-byte aligned) */
    virtio_store64(&cfg->queue_desc, phys + 7);
    virtio_store64(&cfg->queue_avail, phys + 4096);
    virtio_store64(&cfg->queue_used, phys + 8192);
    cfg->queue_enable = 1;
    __sync_synchronize();

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    /* Set up a simple request at the misaligned desc table */
    struct vring misaligned_vr;
    misaligned_vr.desc = (struct vring_desc *)((char *)page + 7);
    misaligned_vr.avail = (struct vring_avail *)((char *)page + 4096);
    misaligned_vr.used = (struct vring_used *)((char *)page + 8192);
    misaligned_vr.size = 16;
    misaligned_vr.queue = 0;

    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);

    *st = 0xFF;

    vv_desc(&misaligned_vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&misaligned_vr, 1, data, 512,
            VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&misaligned_vr, 2, st, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(&misaligned_vr, 0, 0);
    vring_raw_set_avail_idx(&misaligned_vr, 1);

    return vv_kick_and_wait(dev, &misaligned_vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV(T0086, VIRTIO_PCI_DEVICE_BLK, test_desc_table_unaligned,
                  "Descriptor table at non-16-byte aligned address",
                  VIRTIO_SPEC_V1_2, "2.7.5.1");
