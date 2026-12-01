/* SPDX-License-Identifier: Apache-2.0 */
/*
 * L0016: Balloon inflate then re-inflate same PFN.
 *
 * Inflate a PFN, wait for completion, then inflate the same PFN
 * again without an intervening deflate. The device must not
 * crash from double-tracking.
 *
 * Spec 5.5.6.1.
 */
#include "villain/virtio_test.h"

static test_result_t test_balloon_double_inflate(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    uint32_t *pfns = rig_alloc_pages(1);
    uint64_t base = rig_virt_to_phys(rig_alloc_pages(1));
    pfns[0] = (uint32_t)(base >> VIRTIO_BALLOON_PFN_SHIFT);
    uint64_t p = rig_virt_to_phys(pfns);

    vring_raw_set_desc(vr, 0, p, 4, 0, 0);
    VV_TRY(vv_submit_and_wait(dev, vr, 0));

    vring_raw_set_desc(vr, 1, p, 4, 0, 0);
    vring_raw_set_avail(vr, 1, 1);
    vring_raw_set_avail_idx(vr, 2);
    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST(L0016, VIRTIO_PCI_DEVICE_BALLOON, test_balloon_double_inflate,
              "Re-inflate same PFN",
              VIRTIO_SPEC_V1_2, "5.5.6.1");
