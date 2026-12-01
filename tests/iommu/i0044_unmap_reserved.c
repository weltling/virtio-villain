/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0044: IOMMU UNMAP with unmap.reserved nonzero.
 *
 * The UNMAP request body has 4 reserved bytes between virt_end
 * and the tail. They MUST be zero. Submit UNMAP with those
 * bytes set; the device must either ignore them or reject the
 * request, never crash.
 *
 * Spec 5.13.6.4.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_unmap_reserved(struct virtio_dev *dev,
                                               struct vring *vr)
{
    struct virtio_iommu_req_unmap *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_UNMAP;
    req->domain      = 0;
    req->virt_start  = 0x10000;
    req->virt_end    = 0x10FFF;
    memset(req->reserved, 0x5A, sizeof(req->reserved));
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

REGISTER_TEST(I0044, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_unmap_reserved,
              "Unmap with reserved bytes nonzero",
              VIRTIO_SPEC_V1_2, "5.13.6.4");
