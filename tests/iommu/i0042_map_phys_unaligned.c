/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0042: IOMMU MAP with phys_start not aligned to page size.
 *
 * Submit a MAP whose virt range is page-aligned but whose
 * phys_start is not. Spec 5.13.5.6 requires phys_start aligned
 * to the same boundary; the device must reject with RANGE.
 *
 * Spec 5.13.5.6.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_map_phys_unaligned(struct virtio_dev *dev,
                                                   struct vring *vr)
{
    struct virtio_iommu_req_map *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_MAP;
    req->domain      = 0;
    req->virt_start  = 0x10000;
    req->virt_end    = 0x10FFF;
    req->phys_start  = 0x80123;          /* not page aligned */
    req->flags       = VIRTIO_IOMMU_MAP_F_READ;
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->tail - (uint8_t *)req);
    uint64_t tail_phys = req_phys + in_len;

    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, tail_phys, sizeof(req->tail),
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0042, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_map_phys_unaligned,
              "Map with phys_start not aligned to page size",
              VIRTIO_SPEC_V1_2, "5.13.5.6");
