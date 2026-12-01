/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0029: IOMMU PROBE for the first known endpoint.
 *
 * Submit PROBE for endpoint id 0 with a properly sized writable
 * properties area. The device must populate the properties with
 * a sequence of TLV descriptors terminated by NONE, with status
 * VIRTIO_IOMMU_S_OK.
 *
 * Spec 5.13.6.5.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_probe_known(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct virtio_iommu_req_probe *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_PROBE;
    req->endpoint    = 0;
    memset(req->properties, 0xAA, sizeof(req->properties));
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->properties - (uint8_t *)req);
    size_t   out_len  = sizeof(req->properties) + sizeof(req->tail);
    uint64_t out_phys = req_phys + in_len;

    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, out_phys, out_len,
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0029, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_probe_known,
              "Probe a known endpoint and read properties",
              VIRTIO_SPEC_V1_2, "5.13.6.5");
