/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0069: double_kick_no_new_desc
 *
 * Submit a valid request, wait for completion, then kick again without
 * posting anything new. The device must handle the duplicate notification
 * gracefully without crashing or re-processing old descriptors.
 */
#include "villain/virtio_test.h"

static test_result_t test_double_kick(struct virtio_dev *dev,
                                      struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    vring_submit(vr, 0);

    /* First kick - device should process the request */
    test_result_t r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS)
        return r; /* unexpected: device didn't process valid read */

    /* Second kick - nothing new in the ring */
    return vv_kick_expect_reject(dev, vr, VV_TIMEOUT_MS);
}

REGISTER_TEST(T0069, VIRTIO_PCI_DEVICE_BLK, test_double_kick,
              "Duplicate kick after request completion",
              VIRTIO_SPEC_V1_2, "2.7.13");
