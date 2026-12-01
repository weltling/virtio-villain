/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0065: MAP with all flag bits set including reserved.
 *
 * Submit a MAP whose flags field has every defined bit plus
 * the upper reserved bits set. Per spec 5.13.6.3 reserved
 * flags must be zero, so the device must reject with RANGE
 * or UNSUPP.
 *
 * Spec 5.13.6.3.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_map_all_flags(struct virtio_dev *dev,
                                              struct vring *vr)
{
    struct virtio_iommu_req_map *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_MAP;
    req->domain      = 0;
    req->virt_start  = 0x110000;
    req->virt_end    = 0x110FFF;
    req->phys_start  = 0x80000;
    req->flags       = 0xFFFFFFFFu;
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->tail - (uint8_t *)req);

    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, req_phys + in_len, sizeof(req->tail),
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0065, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_map_all_flags,
              "Map with all flag bits set",
              VIRTIO_SPEC_V1_2, "5.13.6.3");
