/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_PMEM_HELPERS_H
#define VV_PMEM_HELPERS_H

#include "rig/pci.h"
#include "villain/virtio_test.h"

static inline test_result_t
pmem_read_config_range(struct virtio_dev *dev, struct pmem_config *range)
{
    if (!dev->device_cfg ||
        dev->device_cfg_length < sizeof(struct pmem_config))
        TFAIL("pmem config range is missing without SHMEM_REGION");

    volatile struct pmem_config *cfg = dev->device_cfg;
    int stable = 0;
    for (int i = 0; i < 100; i++) {
        uint8_t generation = rig_mmio_read8(&dev->common->config_generation);
        range->start = virtio_load64(&cfg->start);
        range->size = virtio_load64(&cfg->size);
        if (generation == rig_mmio_read8(&dev->common->config_generation)) {
            stable = 1;
            break;
        }
    }
    if (!stable)
        TFAIL("pmem config range did not stabilize");

    printf("pmem without SHMEM_REGION: start=0x%llx size=0x%llx\n",
           (unsigned long long)range->start, (unsigned long long)range->size);

    if (range->size == 0)
        TFAIL("pmem config size is zero without SHMEM_REGION");
    if (range->start > UINT64_MAX - (range->size - 1))
        TFAIL("pmem config range overflows the physical address space");
    return TEST_PASS;
}

static inline test_result_t
pmem_read_shmem_range(struct virtio_dev *dev, struct pmem_config *range)
{
    if (dev->shared_memory_length == 0)
        TFAIL("pmem shared memory region is missing");
    if (dev->shared_memory_id != 0)
        TFAIL("pmem shared memory region id is not 0");
    if (dev->shared_memory_bar > 5)
        TFAIL("pmem shared memory BAR is invalid");

    uint64_t base = pci_bar_phys(dev->slot, dev->shared_memory_bar);
    if (base == 0)
        TFAIL("cannot determine pmem shared memory BAR address");
    if (base > UINT64_MAX - dev->shared_memory_offset)
        TFAIL("pmem shared memory address overflows");

    range->start = base + dev->shared_memory_offset;
    range->size = dev->shared_memory_length;
    if (range->start > UINT64_MAX - (range->size - 1))
        TFAIL("pmem shared memory range overflows the physical address space");

    printf("pmem shared memory: start=0x%llx size=0x%llx\n",
           (unsigned long long)range->start, (unsigned long long)range->size);
    return TEST_PASS;
}

static inline test_result_t
pmem_start_queue(struct virtio_dev *dev, struct vring *vr)
{
    rig_mmio_write16(&dev->common->queue_select, 0);
    __sync_synchronize();
    uint16_t size = rig_mmio_read16(&dev->common->queue_size);
    if (size < 2)
        TSKIP("pmem queue cannot hold a FLUSH descriptor chain");
    if (size > 16)
        size = 16;
    if (vring_alloc(vr, size) < 0)
        TFAIL("cannot allocate pmem queue");
    vring_attach(dev, vr, 0);
    uint8_t status = rig_mmio_read8(&dev->common->device_status);
    rig_mmio_write8(&dev->common->device_status,
                   status | VIRTIO_STATUS_DRIVER_OK);
    __sync_synchronize();
    return TEST_PASS;
}

static inline test_result_t
pmem_flush(struct virtio_dev *dev, struct vring *vr)
{
    struct virtio_pmem_req *req = rig_alloc_pages(1);
    struct virtio_pmem_resp *resp = rig_alloc_pages(1);
    uint16_t used_before = vr->used->idx;

    req->type = VIRTIO_PMEM_REQ_TYPE_FLUSH;
    resp->ret = UINT32_MAX;
    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, sizeof(*resp), VRING_DESC_F_WRITE, 0);

    test_result_t result = vv_submit_and_wait(dev, vr, 0);
    if (result != TEST_PASS)
        TFAIL("pmem FLUSH did not complete successfully, result %d", result);
    __sync_synchronize();
    struct vring_used_elem *used = &vr->used->ring[used_before % vr->size];
    if (used->id != 0 || used->len != sizeof(*resp))
        TFAIL("pmem FLUSH completion has id %u and length %u",
              used->id, used->len);
    if (resp->ret != 0)
        TFAIL("pmem FLUSH returned %u instead of success", resp->ret);
    return TEST_PASS;
}

#endif /* VV_PMEM_HELPERS_H */
