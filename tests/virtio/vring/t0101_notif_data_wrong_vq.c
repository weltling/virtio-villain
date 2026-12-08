/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0101: NOTIFICATION_DATA with wrong VQ index in encoded word.
 *
 * Spec 4.1.5.2: The low 16 bits of the notification word carry
 * the VQ index. Write an encoded value where the VQ index field
 * does not match the actual notify register location. The device
 * must validate and reject or ignore the mismatch.
 */
#include "virtio/virtio_test.h"

static test_result_t test_notif_data_wrong_vq(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (!virtio_pci_feature_offered(dev, VIRTIO_F_NOTIFICATION_DATA))
        return TEST_SKIP;

    /* Reinit with NOTIFICATION_DATA */
    virtio_pci_reset(dev);
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    cfg->device_feature_select = 0;
    __sync_synchronize();
    uint32_t f0 = cfg->device_feature;

    /* Negotiate only base transport features + VIRTIO_F_NOTIFICATION_DATA
     * (never accidentally enable VIRTIO_F_RING_PACKED or NOTIF_CONFIG_DATA
     * while driving a split vring). */
    cfg->driver_feature_select = 0;
    cfg->driver_feature = f0;
    cfg->driver_feature_select = 1;
    cfg->driver_feature = virtio_pci_base_features_hi(dev) |
                          (1u << (VIRTIO_F_NOTIFICATION_DATA - 32));
    __sync_synchronize();

    cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();
    if (!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK))
        TREJECT("!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK)");

    struct vring nv;
    vring_alloc(&nv, 16);
    vring_attach(dev, &nv, 0);

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    /* Build request */
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);
    *st = 0xFF;

    vv_desc(&nv, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&nv, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&nv, 2, st, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&nv, 0, 0);
    vring_raw_set_avail_idx(&nv, 1);

    /* Write notify with wrong VQ index (0xFFFF) */
    cfg->queue_select = 0;
    __sync_synchronize();
    uint16_t noff = cfg->queue_notify_off;
    volatile uint32_t *addr = (volatile uint32_t *)
        ((char *)dev->notify_base + (uint32_t)noff *
         dev->notify_off_multiplier);
    uint32_t encoded = (uint32_t)0xFFFF | ((uint32_t)1 << 16);
    *addr = encoded;
    __sync_synchronize();

    usleep(500000);

    if (cfg->device_status == 0)
        TWEDGED("cfg->device_status == 0");
    TREJECT("no device response within timeout");
}

REGISTER_TEST_DEV(T0101, VIRTIO_PCI_DEVICE_BLK, test_notif_data_wrong_vq,
                  "NOTIFICATION_DATA with wrong VQ index",
                  VIRTIO_SPEC_V1_2, "4.1.5.2");
