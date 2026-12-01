/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Z0022: blk_zone_concurrent_ops
 *
 * Submit two zone management operations concurrently on the same
 * zone (ZONE_OPEN + ZONE_CLOSE). Tests that the device serializes
 * or handles concurrent zone operations correctly.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_zone_concurrent(struct virtio_dev *dev,
                                              struct vring *vr)
{
    struct virtio_blk_req *hdr1 = rig_alloc_pages(1);
    struct virtio_blk_req *hdr2 = rig_alloc_pages(1);
    uint8_t *status1 = rig_alloc_pages(1);
    uint8_t *status2 = (uint8_t *)status1 + 64;

    hdr1->type = VIRTIO_BLK_T_ZONE_OPEN;
    hdr1->reserved = 0;
    hdr1->sector = 0;

    hdr2->type = VIRTIO_BLK_T_ZONE_CLOSE;
    hdr2->reserved = 0;
    hdr2->sector = 0;

    *status1 = 0xFF;
    *status2 = 0xFF;

    /* First request: ZONE_OPEN */
    vv_desc(vr, 0, hdr1, sizeof(*hdr1), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, status1, 1, VRING_DESC_F_WRITE, 0);

    /* Second request: ZONE_CLOSE */
    vv_desc(vr, 2, hdr2, sizeof(*hdr2), VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, status2, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(vr, 0, 0);
    vring_raw_set_avail(vr, 1, 2);
    vring_raw_set_avail_idx(vr, 2);

    return vv_kick_and_wait_n(dev, vr, 0, 2, VV_TIMEOUT_MS);
}

REGISTER_TEST(Z0022, VIRTIO_PCI_DEVICE_BLK, test_blk_zone_concurrent,
              "Concurrent zone open and close on same zone",
              VIRTIO_SPEC_V1_3, "5.2.6");
