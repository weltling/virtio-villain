/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Z0018: blk_zone_finish
 *
 * Submit VIRTIO_BLK_T_ZONE_FINISH for zone at sector 0.
 * Spec v1.3 5.2.6: transition zone to full state regardless
 * of write pointer position.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_zone_finish(struct virtio_dev *dev,
                                          struct vring *vr)
{
    struct virtio_blk_req *hdr = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    hdr->type = VIRTIO_BLK_T_ZONE_FINISH;
    hdr->reserved = 0;
    hdr->sector = 0;
    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(Z0018, VIRTIO_PCI_DEVICE_BLK, test_blk_zone_finish,
              "Zone finish command",
              VIRTIO_SPEC_V1_3, "5.2.6");
