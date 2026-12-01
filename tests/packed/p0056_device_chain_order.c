/* SPDX-License-Identifier: Apache-2.0 */
/*
 * P0056: device must respect chain order via F_NEXT.
 *
 * v1.4 2.8.6: F_NEXT links sequential descriptors. The device
 * must follow F_NEXT and not reorder. Submit a 3 descriptor
 * BLK_IN chain; verify completion at the head id.
 */
#include "villain/virtio_test.h"

static test_result_t test(struct virtio_dev *dev, struct vring_packed *vr)
{
    struct virtio_blk_outhdr *h = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    h->type = VIRTIO_BLK_T_IN; h->ioprio = 0; h->sector = 0;
    *status = 0xFF;

    uint16_t head = vr->next_avail;
    uint8_t wrap = vr->wrap_counter;
    vring_packed_set_desc(vr, head, rig_virt_to_phys(h), sizeof(*h),
                          head, VRING_PACKED_DESC_F_NEXT);
    vring_packed_advance(vr);
    uint16_t mid = vr->next_avail;
    vring_packed_set_desc(vr, mid, rig_virt_to_phys(data), 512, head,
                          VRING_PACKED_DESC_F_NEXT |
                          VRING_PACKED_DESC_F_WRITE);
    vring_packed_advance(vr);
    uint16_t tail = vr->next_avail;
    vring_packed_set_desc(vr, tail, rig_virt_to_phys(status), 1, head,
                          VRING_PACKED_DESC_F_WRITE);
    vring_packed_advance(vr);

    return vv_kick_and_wait_packed(dev, vr, vr->queue, head, wrap,
                                   VV_TIMEOUT_MS);
}

REGISTER_TEST_PACKED(P0056, VIRTIO_PCI_DEVICE_BLK, test,
                     "Device follows F_NEXT chain order",
                     VIRTIO_SPEC_V1_4, "2.8.6");
