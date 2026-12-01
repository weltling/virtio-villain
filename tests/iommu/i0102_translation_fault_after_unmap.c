/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0102: re MAP after UNMAP succeeds (no stale entry).
 *
 * v1.4 5.13.6.3 and 5.13.6.4: after UNMAP the virt range is
 * free for reuse. ATTACH a fresh domain, MAP a page, UNMAP
 * it, then MAP the same range again with the same domain.
 * All three sub requests must complete OK.
 */
#include "villain/virtio_test.h"
#include "villain/virtio_iommu.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    struct virtio_iommu_req_attach *a = rig_alloc_pages(1);
    struct virtio_iommu_req_map    *m = rig_alloc_pages(1);
    struct virtio_iommu_req_unmap  *u = rig_alloc_pages(1);

    a->head.type = VIRTIO_IOMMU_T_ATTACH;
    a->domain = 0xA201; a->endpoint = 0; a->tail.status = 0xFF;
    vv_desc(vr, 0, a, (uint32_t)((uint8_t *)&a->tail - (uint8_t *)a),
            VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, &a->tail, sizeof(a->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 0, 0);
    vring_raw_set_avail_idx(vr, 1);
    test_result_t r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;

    m->head.type = VIRTIO_IOMMU_T_MAP;
    m->domain = 0xA201;
    m->virt_start = 0; m->virt_end = 0xFFF;
    m->phys_start = 0; m->flags = VIRTIO_IOMMU_MAP_F_READ;
    m->tail.status = 0xFF;
    vv_desc(vr, 2, m, (uint32_t)((uint8_t *)&m->tail - (uint8_t *)m),
            VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, &m->tail, sizeof(m->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 1, 2);
    vring_raw_set_avail_idx(vr, 2);
    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;

    u->head.type = VIRTIO_IOMMU_T_UNMAP;
    u->domain = 0xA201;
    u->virt_start = 0; u->virt_end = 0xFFF;
    u->tail.status = 0xFF;
    vv_desc(vr, 4, u, (uint32_t)((uint8_t *)&u->tail - (uint8_t *)u),
            VRING_DESC_F_NEXT, 5);
    vv_desc(vr, 5, &u->tail, sizeof(u->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 2, 4);
    vring_raw_set_avail_idx(vr, 3);
    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;

    /* Re MAP the same range. */
    m->tail.status = 0xFF;
    vv_desc(vr, 6, m, (uint32_t)((uint8_t *)&m->tail - (uint8_t *)m),
            VRING_DESC_F_NEXT, 7);
    vv_desc(vr, 7, &m->tail, sizeof(m->tail), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 3, 6);
    vring_raw_set_avail_idx(vr, 4);
    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST(I0102, VIRTIO_PCI_DEVICE_IOMMU, test,
              "ATTACH MAP UNMAP MAP same range",
              VIRTIO_SPEC_V1_4, "5.13.6.3");
