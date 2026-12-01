/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0002: blk_sector_plus_len_overflow
 *
 * Submit a read where sector * 512 + data_len wraps around 64-bit.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_sector_plus_len_overflow(struct virtio_dev *dev,
                                                       struct vring *vr)
{
    struct virtio_blk_outhdr *hdr =
        blk_hdr(VIRTIO_BLK_T_IN, 0xFFFFFFFFFFFFFFFEULL);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    /*
     * sector near max: sector * 512 is close to 2^64.
     * Adding data length wraps around.
     */
    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 4096, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(B0002, VIRTIO_PCI_DEVICE_BLK, test_blk_sector_plus_len_overflow,
              "sector * 512 + data_len wraps 64-bit",
              VIRTIO_SPEC_V1_2, "5.2.6");
