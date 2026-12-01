/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0078: iommu_unmap_zero_length_range
 *
 * Submit UNMAP with virt_start == virt_end + 1 (zero length).
 * Spec 5.13.6.4 says the device must validate range bounds.
 * A zero length unmap must not corrupt internal page tables
 * or crash the device.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_unmap_zero(struct virtio_dev *dev,
                                           struct vring *vr)
{
    struct virtio_iommu_req_unmap *req = rig_alloc_pages(1);

    req->head.type = VIRTIO_IOMMU_T_UNMAP;
    req->domain = 1;
    req->virt_start = 0x1000;
    req->virt_end = 0x0FFF;  /* end < start => zero length */
    req->tail.status = 0xFF;

    uint64_t base = rig_virt_to_phys(req);
    size_t in_len = (size_t)((uint8_t *)&req->tail - (uint8_t *)req);

    vring_raw_set_desc(vr, 0, base, (uint32_t)in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, base + in_len, sizeof(req->tail),
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0078, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_unmap_zero,
              "UNMAP with zero length range",
              VIRTIO_SPEC_V1_2, "5.13.6.4");
