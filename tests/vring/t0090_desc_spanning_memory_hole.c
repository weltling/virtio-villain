/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0090: Set descriptor addr+len to span across a memory hole.
 *
 * Spec 2.7.5: Descriptor addresses must reference valid guest memory.
 * Set addr to a valid page but len large enough to extend way beyond
 * guest RAM end. The device must not crash when accessing invalid
 * physical addresses.
 */
#include "villain/virtio_test.h"

static test_result_t test_desc_spanning_hole(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    uint64_t ram_top = rig_parse_ram_top();
    uint64_t data_phys;
    if (!ram_top ||
        !rig_alloc_page_near_ram_top(ram_top, &data_phys))
        return TEST_SKIP;
    uint64_t span = ram_top - data_phys + PAGE_SIZE;
    if (span > UINT32_MAX)
        return TEST_SKIP;

    /* Header descriptor (valid) */
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);

    /*
     * Data descriptor starts in a valid high page and extends one page
     * past the detected end of RAM.
     */
    vring_raw_set_desc(vr, 1, data_phys, (uint32_t)span,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);

    /* Status descriptor (valid) */
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(T0090, VIRTIO_PCI_DEVICE_BLK, test_desc_spanning_hole,
              "Descriptor addr+len spans across memory hole beyond RAM",
              VIRTIO_SPEC_V1_2, "2.7.5");
