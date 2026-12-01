/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0043: IOMMU DETACH with reserved bytes nonzero.
 *
 * The DETACH request body has 8 reserved bytes between
 * endpoint and tail. They MUST be zero. Submit DETACH with
 * those bytes carrying garbage and verify the device either
 * ignores them or rejects the request, never crashes.
 *
 * Spec 5.13.6.2.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_detach_reserved(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct virtio_iommu_req_detach *req = rig_alloc_pages(1);

    req->head.type = VIRTIO_IOMMU_T_DETACH;
    req->domain    = 0;
    req->endpoint  = 0;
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

REGISTER_TEST(I0043, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_detach_reserved,
              "Detach with reserved bytes nonzero",
              VIRTIO_SPEC_V1_2, "5.13.6.2");
