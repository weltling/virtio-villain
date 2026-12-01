/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0072: Read request with status descriptor marked readable
 *
 * The status byte must be device-writable. Submit a READ where
 * the final (status) descriptor lacks VRING_DESC_F_WRITE.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_status_readable(struct virtio_dev *dev,
                                              struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    /* Status NOT writable (no WRITE flag) */
    vv_desc(vr, 2, status, 1, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(B0072, VIRTIO_PCI_DEVICE_BLK, test_blk_status_readable,
              "Read request with status descriptor not device-writable",
              VIRTIO_SPEC_V1_2, "5.2.6");
