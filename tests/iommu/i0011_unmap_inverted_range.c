/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0011: IOMMU UNMAP with virt_end below virt_start.
 *
 * Same constraint as MAP: virt_start must not exceed virt_end. An
 * inverted UNMAP range must be rejected with RANGE, never crash.
 *
 * Spec 5.13.6.4.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_unmap_inverted_range(struct virtio_dev *dev,
                                                     struct vring *vr)
{
    struct virtio_iommu_req_unmap *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_UNMAP;
    req->domain      = 0;
    req->virt_start  = 0x200000;
    req->virt_end    = 0x100000;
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

REGISTER_TEST(I0011, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_unmap_inverted_range,
              "Unmap with virt_end below virt_start",
              VIRTIO_SPEC_V1_2, "5.13.6.4");
