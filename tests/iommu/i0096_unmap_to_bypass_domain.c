/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0096: UNMAP from a bypass mode domain.
 *
 * v1.4 5.13.6.4: a UNMAP on a bypass mode domain (no
 * mappings) must be rejected or no op.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    cfg->device_feature_select = 0;
    __sync_synchronize();
    if (!(cfg->device_feature & (1U << VIRTIO_IOMMU_F_BYPASS)))
        return TEST_SKIP;

    struct virtio_iommu_req_attach *a = rig_alloc_pages(1);
    struct virtio_iommu_req_unmap  *u = rig_alloc_pages(1);

    a->head.type = VIRTIO_IOMMU_T_ATTACH;
    a->domain = 0x9601; a->endpoint = 0;
    a->flags = VIRTIO_IOMMU_ATTACH_F_BYPASS;
    a->tail.status = 0xFF;
    vv_desc(vr, 0, a, (uint32_t)((uint8_t *)&a->tail - (uint8_t *)a),
            VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, &a->tail, sizeof(a->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 0, 0);
    vring_raw_set_avail_idx(vr, 1);
    test_result_t r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;

    u->head.type = VIRTIO_IOMMU_T_UNMAP;
    u->domain = 0x9601;
    u->virt_start = 0; u->virt_end = 0xFFF;
    u->tail.status = 0xFF;
    vv_desc(vr, 2, u, (uint32_t)((uint8_t *)&u->tail - (uint8_t *)u),
            VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, &u->tail, sizeof(u->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 1, 2);
    vring_raw_set_avail_idx(vr, 2);
    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST_REQUIRES(I0096, VIRTIO_PCI_DEVICE_IOMMU, test,
              "UNMAP from a bypass mode domain",
              VIRTIO_SPEC_V1_4, "5.13.6.4",
              (1ULL << VIRTIO_IOMMU_F_BYPASS), 0);
