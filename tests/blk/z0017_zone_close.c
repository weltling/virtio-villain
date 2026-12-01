/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Z0017: blk_zone_close
 *
 * Submit VIRTIO_BLK_T_ZONE_CLOSE for zone at sector 0.
 * Spec v1.3 5.2.6: the device should transition an open zone
 * to closed state.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_zone_close(struct virtio_dev *dev,
                                         struct vring *vr)
{
    struct virtio_blk_req *hdr = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    hdr->type = VIRTIO_BLK_T_ZONE_CLOSE;
    hdr->reserved = 0;
    hdr->sector = 0;
    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(Z0017, VIRTIO_PCI_DEVICE_BLK, test_blk_zone_close,
              "Zone close command",
              VIRTIO_SPEC_V1_3, "5.2.6");
