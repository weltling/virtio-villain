/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0032: IOMMU ATTACH with F_BYPASS flag set.
 *
 * Submit ATTACH with the per-attach F_BYPASS flag (bit 0). The
 * endpoint should be attached in bypass mode if the device
 * negotiated VIRTIO_IOMMU_F_BYPASS_CONFIG. If the feature is
 * not present the device may reject with UNSUPP, but must not
 * crash either way.
 *
 * Spec 5.13.5.1.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_attach_bypass(struct virtio_dev *dev,
                                              struct vring *vr)
{
    struct virtio_iommu_req_attach *req = rig_alloc_pages(1);

    req->head.type = VIRTIO_IOMMU_T_ATTACH;
    req->domain    = 1;
    req->endpoint  = 0;
    req->flags     = VIRTIO_IOMMU_ATTACH_F_BYPASS;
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

REGISTER_TEST(I0032, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_attach_bypass,
              "Attach with F_BYPASS flag set",
              VIRTIO_SPEC_V1_2, "5.13.5.1");
