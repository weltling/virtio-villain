/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0131: Concurrent writes to same sector from two queues.
 *
 * Submit write requests to the same sector from two different queues
 * simultaneously. Tests device-side serialization / race handling.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_same_sector_two_queues(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    uint16_t nq = cfg->num_queues;

    if (nq < 2)
        return TEST_SKIP;

    /* Reset and reinit with 2 queues */
    virtio_pci_reset(dev);
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();
    cfg->device_feature_select = 0;
    __sync_synchronize();
    cfg->driver_feature_select = 0;
    cfg->driver_feature = cfg->device_feature;
    cfg->driver_feature_select = 1;
    cfg->driver_feature = virtio_pci_base_features_hi(dev);
    cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();
    if (!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK))
        return TEST_SKIP;

    struct vring vr0, vr1;
    vring_alloc(&vr0, 16);
    vring_alloc(&vr1, 16);
    vring_attach(dev, &vr0, 0);
    vring_attach(dev, &vr1, 1);

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    struct virtio_blk_outhdr *hdr0 = blk_hdr(VIRTIO_BLK_T_OUT, 0);
    uint8_t *data0 = rig_alloc_pages(1);
    uint8_t *status0 = rig_alloc_pages(1);
    struct virtio_blk_outhdr *hdr1 = blk_hdr(VIRTIO_BLK_T_OUT, 0);
    uint8_t *data1 = rig_alloc_pages(1);
    uint8_t *status1 = rig_alloc_pages(1);

    memset(data0, 0xAA, 512);
    *status0 = 0xFF;

    memset(data1, 0xBB, 512);
    *status1 = 0xFF;

    /* Queue 0 */
    vv_desc(&vr0, 0, hdr0, sizeof(*hdr0), VRING_DESC_F_NEXT, 1);
    vv_desc(&vr0, 1, data0, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(&vr0, 2, status0, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&vr0, 0, 0);
    vring_raw_set_avail_idx(&vr0, 1);

    /* Queue 1 */
    vv_desc(&vr1, 0, hdr1, sizeof(*hdr1), VRING_DESC_F_NEXT, 1);
    vv_desc(&vr1, 1, data1, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(&vr1, 2, status1, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&vr1, 0, 0);
    vring_raw_set_avail_idx(&vr1, 1);

    __sync_synchronize();
    virtio_pci_kick(dev, vr0.queue);
    virtio_pci_kick(dev, vr1.queue);

    int elapsed = 0;
    while (elapsed < VV_TIMEOUT_MS * 1000) {
        usleep(10000);
        __sync_synchronize();
        if (vr0.used->idx >= 1 && vr1.used->idx >= 1)
            return TEST_PASS;
        elapsed += 10000;
    }

    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    TREJECT("no device response within timeout");
}

REGISTER_TEST_DEV(B0131, VIRTIO_PCI_DEVICE_BLK, test_blk_same_sector_two_queues,
                  "Concurrent writes to same sector from two queues",
                  VIRTIO_SPEC_V1_2, "5.2.6");
