/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Z0012: ZONE_RESET_ALL with nonzero sector field
 *
 * Spec 5.2.6.6 (v1.3): "In VIRTIO_BLK_T_ZONE_RESET_ALL request,
 * the driver MUST set the field sector to 0."
 *
 * Submit ZONE_RESET_ALL with sector = 0xDEAD to violate this.
 */
#include "villain/virtio_test.h"

static test_result_t test_zone_reset_all_nonzero(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    struct virtio_blk_req *hdr = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    hdr->type = VIRTIO_BLK_T_ZONE_RESET_ALL;
    hdr->reserved = 0;
    hdr->sector = 0xDEAD; /* violates: MUST be 0 */
    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(Z0012, VIRTIO_PCI_DEVICE_BLK, test_zone_reset_all_nonzero,
              "ZONE_RESET_ALL with sector != 0 (MUST be zero)",
              VIRTIO_SPEC_V1_3, "5.2.6.6");
