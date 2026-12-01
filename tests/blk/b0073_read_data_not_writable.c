/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0073: Read request with data descriptor NOT writable
 *
 * For VIRTIO_BLK_T_IN (read), the data descriptor must be
 * device-writable. Submit a READ where the data lacks WRITE flag.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_read_data_not_writable(struct virtio_dev *dev,
                                                     struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    /* Data NOT writable — wrong for a read request */
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(B0073, VIRTIO_PCI_DEVICE_BLK, test_blk_read_data_not_writable,
              "Read request with data descriptor not device-writable",
              VIRTIO_SPEC_V1_2, "5.2.6");
