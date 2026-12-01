/* SPDX-License-Identifier: Apache-2.0 */
/*
 * P0015: packed_wrap_at_idx_zero
 *
 * Submit a descriptor with the wrap counter already toggled at index 0,
 * simulating a queue that has wrapped multiple times. Tests that the
 * device correctly tracks the wrap counter phase independently of the
 * descriptor index.
 */
#include "villain/virtio_test.h"

static test_result_t test_packed_wrap_at_zero(struct virtio_dev *dev,
                                             struct vring_packed *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    uint64_t hdr_phys = rig_virt_to_phys(hdr);
    uint64_t data_phys = rig_virt_to_phys(data);
    uint64_t status_phys = rig_virt_to_phys(status);

    /*
     * Manually advance wrap counter by filling the entire queue once,
     * then submitting a real request starting at index 0 with
     * toggled wrap counter.
     */
    uint16_t qsz = vr->size;

    /* Fill the ring with dummy descriptors to wrap once */
    for (uint16_t i = 0; i < qsz; i++) {
        vring_packed_set_desc(vr, i, hdr_phys, sizeof(*hdr), i, 0);
        vring_packed_advance(vr);
    }

    /* Now wrap counter is toggled and next_avail is back to 0 */
    uint8_t wc = vr->wrap_counter;

    /* Submit real request at index 0 with new wrap counter phase */
    vring_packed_set_desc(vr, 0, hdr_phys, sizeof(*hdr), 0,
                          VRING_PACKED_DESC_F_NEXT);
    vring_packed_set_desc(vr, 1, data_phys, 512, 1,
                          VRING_PACKED_DESC_F_NEXT | VRING_PACKED_DESC_F_WRITE);
    vring_packed_set_desc(vr, 2, status_phys, 1, 2,
                          VRING_PACKED_DESC_F_WRITE);

    return vv_kick_and_wait_packed(dev, vr, 0, 2, wc, VV_TIMEOUT_MS);
}

REGISTER_TEST_PACKED(P0015, VIRTIO_PCI_DEVICE_BLK, test_packed_wrap_at_zero,
                     "Wrapped queue submitting at idx 0 with toggled counter",
                     VIRTIO_SPEC_V1_2, "2.8.21");
