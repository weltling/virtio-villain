/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0021: blk_secure_erase_without_feature
 *
 * Submit a SECURE ERASE request without having negotiated
 * VIRTIO_BLK_F_SECURE_ERASE. The device must return UNSUPP.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_secure_erase_no_feature(struct virtio_dev *dev,
                                                      struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_SECURE_ERASE, 0);
    struct virtio_blk_discard_write_zeroes *seg = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    seg->sector = 0;
    seg->num_sectors = 8;
    seg->flags = 0;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, seg, sizeof(*seg), VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(B0021, VIRTIO_PCI_DEVICE_BLK, test_blk_secure_erase_no_feature,
              "SECURE ERASE without VIRTIO_BLK_F_SECURE_ERASE",
              VIRTIO_SPEC_V1_2, "5.2.6");
