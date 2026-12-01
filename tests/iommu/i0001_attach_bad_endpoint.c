/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0001: IOMMU attach with invalid endpoint.
 *
 * Issue ATTACH for an endpoint id the device never reported. The
 * device should respond with a non OK status (typically NOENT or
 * IOERR) but stay alive.
 *
 * Spec 5.13.6.1: ATTACH requests with unknown endpoints should not
 * crash the device.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_attach_bad_endpoint(struct virtio_dev *dev,
                                                    struct vring *vr)
{
    struct virtio_iommu_req_attach *req = rig_alloc_pages(1);

    req->head.type = VIRTIO_IOMMU_T_ATTACH;
    req->domain    = 1;
    req->endpoint  = 0xDEADBEEF;
    req->flags     = 0;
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

REGISTER_TEST(I0001, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_attach_bad_endpoint,
              "Attach with unknown endpoint id",
              VIRTIO_SPEC_V1_2, "5.13.6.1");
