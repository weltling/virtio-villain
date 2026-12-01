/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0015: IOMMU PROBE with truncated output buffer.
 *
 * Submit a PROBE request whose writable descriptor is shorter
 * than the spec mandated output area (properties + tail). The
 * device must reject with IOERR or stay silent, never crash.
 *
 * Spec 5.13.6.5.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_probe_short_output(struct virtio_dev *dev,
                                                   struct vring *vr)
{
    struct virtio_iommu_req_probe *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_PROBE;
    req->endpoint    = 0;
    req->tail.status = 0xFF;

    uint64_t req_phys = rig_virt_to_phys(req);
    size_t   in_len   = (size_t)((uint8_t *)&req->properties - (uint8_t *)req);
    uint64_t out_phys = req_phys + in_len;

    /* Writable side covers only the tail status byte: properties
     * area is truncated to zero. */
    vring_raw_set_desc(vr, 0, req_phys, in_len,
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, out_phys + sizeof(req->properties),
                       sizeof(req->tail),
                       VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(I0015, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_probe_short_output,
              "Probe with truncated properties area",
              VIRTIO_SPEC_V1_2, "5.13.6.5");
