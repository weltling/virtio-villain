/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0063: PROBE response split across two writable descriptors.
 *
 * Place the request header in one read-only descriptor and the
 * response (properties + tail) in two writable descriptors
 * chained via NEXT. The spec lets the device write across any
 * descriptor chain layout, so the response must arrive without
 * crashing the device.
 *
 * Spec 5.13.6.5, 2.7.13.3.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_probe_split_out(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct virtio_iommu_req_probe *req = rig_alloc_pages(1);
    uint8_t *out2 = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_PROBE;
    req->endpoint    = 0;
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->properties - (uint8_t *)req);
    size_t   half     = sizeof(req->properties) / 2;

    /* Header (read-only). */
    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    /* First half of properties. */
    vring_raw_set_desc(vr, 1, req_phys + in_len, half,
                       VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    /* Second half of properties + tail in a different page. */
    vv_desc(vr, 2, out2, (sizeof(req->properties) - half) + sizeof(req->tail),
            VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0063, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_probe_split_out,
              "Probe response split over two writable descriptors",
              VIRTIO_SPEC_V1_2, "5.13.6.5");
