/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0027: IOMMU MAP with conflicting READ and WRITE flags
 * combined with MMIO.
 *
 * Set READ | WRITE | MMIO simultaneously. The spec defines all
 * three bits but does not require they be set together. Some
 * implementations key off MMIO to choose the backing pool; mixing
 * RAM-style flags with MMIO is unusual.
 *
 * Spec 5.13.6.3.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test_iommu_map_rw_mmio(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct virtio_iommu_req_map *req = rig_alloc_pages(1);

    req->head.type   = VIRTIO_IOMMU_T_MAP;
    req->domain      = 0;
    req->virt_start  = 0x20000;
    req->virt_end    = 0x20FFF;
    req->phys_start  = 0xFEE00000;
    req->flags       = VIRTIO_IOMMU_MAP_F_READ |
                       VIRTIO_IOMMU_MAP_F_WRITE |
                       VIRTIO_IOMMU_MAP_F_MMIO;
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

REGISTER_TEST(I0027, VIRTIO_PCI_DEVICE_IOMMU, test_iommu_map_rw_mmio,
              "Map with READ|WRITE|MMIO together",
              VIRTIO_SPEC_V1_2, "5.13.6.3");
