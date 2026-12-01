/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0038: use_feature_not_negotiated
 *
 * Send a DISCARD request without negotiating VIRTIO_BLK_F_DISCARD.
 * The device should return UNSUPP or reject, not crash.
 */
#include "villain/virtio_test.h"

static test_result_t test_use_feature_not_negotiated(struct virtio_dev *dev,
                                                     struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_DISCARD, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    /* Discard request header */
    *status = 0xFF;

    /* Discard segment: sector=0, num_sectors=1, flags=0 */
    uint64_t *seg_sector = (uint64_t *)data;
    uint32_t *seg_num = (uint32_t *)(data + 8);
    *seg_sector = 0;
    *seg_num = 1;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(T0038, VIRTIO_PCI_DEVICE_BLK, test_use_feature_not_negotiated,
              "DISCARD request without negotiating feature",
              VIRTIO_SPEC_V1_2, "5.2.6");
