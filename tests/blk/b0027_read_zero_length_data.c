/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0027: blk_read_zero_length_data
 *
 * Submit a READ request with a zero-length data descriptor. The device
 * must handle the case where it's asked to read 0 bytes without crashing
 * or corrupting adjacent memory.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_read_zero_length(struct virtio_dev *dev,
                                               struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    uint64_t hdr_phys = rig_virt_to_phys(hdr);
    uint64_t status_phys = rig_virt_to_phys(status);

    /* Header (readable) -> data with len=0 (writable) -> status (writable) */
    vring_raw_set_desc(vr, 0, hdr_phys, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 0, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vring_raw_set_desc(vr, 2, status_phys, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(B0027, VIRTIO_PCI_DEVICE_BLK, test_blk_read_zero_length,
              "READ request with zero-length data descriptor",
              VIRTIO_SPEC_V1_2, "5.2.6");
