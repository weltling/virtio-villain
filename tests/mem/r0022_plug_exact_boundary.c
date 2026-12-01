/* SPDX-License-Identifier: Apache-2.0 */
/*
 * R0022: Plug at exact block boundaries.
 *
 * Spec 5.15.6.1: Verify that plugging exactly the first block
 * and last block of the usable region are handled correctly.
 * Both addresses must be block_size aligned and within range.
 */
#include "villain/virtio_test.h"

static test_result_t test_mem_plug_exact_boundary(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    volatile uint8_t *cfg = (volatile uint8_t *)dev->device_cfg;
    uint64_t block_size = *(volatile uint64_t *)cfg;
    uint64_t region_addr = *(volatile uint64_t *)(cfg + 16);
    uint64_t usable_size = *(volatile uint64_t *)(cfg + 32);

    if (block_size == 0 || usable_size < block_size * 2)
        return TEST_SKIP;

    struct virtio_mem_req *req = rig_alloc_pages(1);
    struct virtio_mem_resp *resp = rig_alloc_pages(1);

    /* Plug last block in usable region */
    memset(resp, 0xFF, sizeof(*resp));
    req->type = VIRTIO_MEM_REQ_PLUG;
    req->addr = region_addr + usable_size - block_size;
    req->nb_blocks = 1;

    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, sizeof(*resp), VRING_DESC_F_WRITE, 0);
    VV_TRY(vv_submit_and_wait(dev, vr, 0));

    /* Plug first block */
    memset(req, 0, sizeof(*req));
    memset(resp, 0xFF, sizeof(*resp));
    req->type = VIRTIO_MEM_REQ_PLUG;
    req->addr = region_addr;
    req->nb_blocks = 1;

    vv_desc(vr, 2, req, sizeof(*req), VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, resp, sizeof(*resp), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 1, 2);
    vring_raw_set_avail_idx(vr, 2);

    return vv_kick_and_wait(dev, vr, 1, VV_TIMEOUT_MS);
}

REGISTER_TEST(R0022, VIRTIO_PCI_DEVICE_MEM, test_mem_plug_exact_boundary,
              "Plug at exact first and last block boundaries",
              VIRTIO_SPEC_V1_2, "5.15.6.1");
