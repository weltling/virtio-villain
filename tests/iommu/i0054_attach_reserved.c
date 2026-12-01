/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0054: ATTACH with reserved bytes nonzero.
 *
 * The ATTACH request body has 4 reserved bytes after flags
 * that must be zero. Submit ATTACH with the bytes set and
 * verify the device either ignores them or rejects without
 * crashing.
 *
 * Spec 5.13.5.1.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_attach_reserved(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct virtio_iommu_req_attach *req = rig_alloc_pages(1);

    req->head.type = VIRTIO_IOMMU_T_ATTACH;
    req->domain    = 0;
    req->endpoint  = 0;
    req->flags     = 0;
    memset(req->reserved, 0x5A, sizeof(req->reserved));
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->tail - (uint8_t *)req);

    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, req_phys + in_len, sizeof(req->tail),
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0054, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_attach_reserved,
              "Attach with reserved bytes nonzero",
              VIRTIO_SPEC_V1_2, "5.13.5.1");
