/* SPDX-License-Identifier: Apache-2.0 */
/*
 * R0046: A plug after a host resize is reflected in plugged_size.
 *
 * The host raises requested_size to two blocks. Spec 5.15.4.2: the
 * device MUST set usable_region_size to requested_size or greater.
 * Spec 5.15.6.3.2: the device MUST acknowledge a PLUG of unplugged
 * blocks inside the usable region and MUST reflect it in plugged_size.
 * Plug two blocks at the start of the region and check both.
 */
#include "virtio/virtio_test.h"

static test_result_t test_mem_plug_after_resize(struct virtio_dev *dev,
                                                struct vring *vr)
{
    if (!dev->device_cfg ||
        dev->device_cfg_length < sizeof(struct virtio_mem_config))
        TSKIP("memory device configuration is unavailable");
    volatile struct virtio_mem_config *cfg =
        (volatile struct virtio_mem_config *)dev->device_cfg;
    uint64_t block = cfg->block_size;
    if (block == 0 || cfg->region_size < 2 * block)
        TSKIP("memory region holds fewer than two blocks");
    if (cfg->plugged_size != 0)
        TSKIP("memory device already has plugged blocks");

    puts("vv-r0046-ready");
    fflush(stdout);
    uint64_t requested = 0;
    for (int i = 0; i < 10 * VV_TIMEOUT_MS && requested < 2 * block; i++) {
        __sync_synchronize();
        requested = cfg->requested_size;
        usleep(1000);
    }
    if (requested < 2 * block)
        TSKIP("host did not raise requested_size");
    uint64_t usable = cfg->usable_region_size;
    if (usable < requested)
        TFAIL("usable_region_size 0x%llx is below requested_size 0x%llx",
              (unsigned long long)usable, (unsigned long long)requested);

    struct virtio_mem_req *req = rig_alloc_pages(1);
    struct virtio_mem_resp *resp = rig_alloc_pages(1);
    req->type = VIRTIO_MEM_REQ_PLUG;
    req->addr = cfg->addr;
    req->nb_blocks = 2;
    resp->type = 0xffff;
    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, sizeof(*resp), VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(vv_wait_used_one(vr, previous, 0, NULL, VV_TIMEOUT_MS));
    __sync_synchronize();
    if (resp->type == VIRTIO_MEM_RESP_BUSY)
        TSKIP("memory device is busy");
    if (resp->type != VIRTIO_MEM_RESP_ACK)
        TFAIL("PLUG of two unplugged usable blocks returned %u, expected ACK",
              resp->type);
    uint64_t plugged = cfg->plugged_size;
    if (plugged != 2 * block)
        TFAIL("plugged_size 0x%llx after plugging two 0x%llx byte blocks",
              (unsigned long long)plugged, (unsigned long long)block);
    return TEST_PASS;
}

REGISTER_TEST(R0046, VIRTIO_PCI_DEVICE_MEM, test_mem_plug_after_resize,
              "Plug after a host resize is reflected in plugged_size",
              VIRTIO_SPEC_V1_4, "5.15.6.3.2");
