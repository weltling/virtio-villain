/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_HOST_SYNC_H
#define VV_HOST_SYNC_H

#include "virtio/mmio_helpers.h"

#include <errno.h>
#include <time.h>

struct vv_host_sync {
    struct virtio_dev pci;
    struct virtio_mmio_dev mmio;
    struct virtio_dev *device;
    struct virtio_mmio_dev *mmio_device;
    struct vring queue;
    struct vring *ring;
    struct virtio_blk_outhdr *header;
    uint8_t *data;
    uint8_t *status;
    uint16_t completed;
    int owned;
};

static inline int vv_host_timeout_ms(void)
{
    return VV_TIMEOUT_MS * (vv_wait_scale > 0 ? vv_wait_scale : 1);
}

static inline test_result_t vv_host_sync_use(struct vv_host_sync *sync,
                                             struct virtio_dev *pci,
                                             struct virtio_mmio_dev *mmio,
                                             struct vring *ring)
{
    sync->device = pci;
    sync->mmio_device = mmio;
    sync->ring = ring;
    sync->completed = ring->used->idx;
    sync->header = blk_hdr(VIRTIO_BLK_T_IN, 0);
    sync->data = rig_alloc_pages(1);
    sync->status = rig_alloc_pages(1);
    vv_desc(ring, 0, sync->header, sizeof(*sync->header), VRING_DESC_F_NEXT, 1);
    vv_desc(ring, 1, sync->data, 512,
            VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(ring, 2, sync->status, 1, VRING_DESC_F_WRITE, 0);
    return TEST_PASS;
}

static inline test_result_t vv_host_sync_close(struct vv_host_sync *sync)
{
    if (!sync->owned)
        return TEST_PASS;
    sync->owned = 0;
    if (sync->device) {
        virtio_pci_reset(sync->device);
        if (sync->device->common->device_status != 0)
            TFAIL("host synchronization block reset did not complete");
    } else {
        virtio_mmio_reset(sync->mmio_device);
        if (mmio_read32(sync->mmio_device, VIRTIO_MMIO_STATUS) != 0)
            TFAIL("host synchronization MMIO block reset did not complete");
    }
    return TEST_PASS;
}

static inline test_result_t vv_host_sync_open(struct vv_host_sync *sync)
{
    memset(sync, 0, sizeof(*sync));
    if (virtio_pci_find(VIRTIO_PCI_DEVICE_BLK, &sync->pci) == 0) {
        sync->device = &sync->pci;
        sync->owned = 1;
        if (virtio_pci_init(sync->device) < 0)
            TFAIL("host synchronization block initialization failed");
        sync->device->common->queue_select = 0;
        __sync_synchronize();
        if (sync->device->common->queue_size < 4)
            TSKIP("host synchronization requires a block queue of size 4");
        vring_alloc(&sync->queue, 4);
        vring_attach(sync->device, &sync->queue, 0);
        sync->device->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    } else {
        if (virtio_mmio_find_type(&sync->mmio, 2) < 0)
            TSKIP("host synchronization requires a virtio-blk device");
        sync->mmio_device = &sync->mmio;
        sync->owned = 1;
        if (virtio_mmio_init(sync->mmio_device) < 0)
            TFAIL("host synchronization MMIO block initialization failed");
        vring_alloc(&sync->queue, 4);
        VV_TRY(mmio_bind_queue(sync->mmio_device, &sync->queue, 0));
        mmio_write32(sync->mmio_device, VIRTIO_MMIO_STATUS,
                     mmio_read32(sync->mmio_device, VIRTIO_MMIO_STATUS)
                     | VIRTIO_MMIO_STATUS_DRIVER_OK);
    }
    __sync_synchronize();
    return vv_host_sync_use(sync, sync->device, sync->mmio_device, &sync->queue);
}

static inline test_result_t vv_host_sync_read(struct vv_host_sync *sync,
                                              uint64_t sector)
{
    struct vring *ring = sync->ring;
    sync->header->sector = sector;
    *sync->status = 0xff;
    vring_submit(ring, 0);
    if (sync->device)
        virtio_pci_kick(sync->device, ring->queue);
    else
        virtio_mmio_kick(sync->mmio_device, ring->queue);
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        __sync_synchronize();
        if (ring->used->idx != sync->completed) {
            uint16_t expected = sync->completed + 1;
            if (ring->used->idx != expected ||
                ring->used->ring[sync->completed % ring->size].id != 0)
                TFAIL("unexpected host synchronization block completion");
            if (*sync->status != VIRTIO_BLK_S_OK)
                TFAIL("host synchronization block status %u", *sync->status);
            sync->completed = expected;
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("host synchronization block read did not complete");
}

static inline test_result_t vv_host_sync_wait(struct vv_host_sync *sync,
                                              const char *first,
                                              const char *second,
                                              unsigned *matched)
{
    struct timespec start, now;
    if (clock_gettime(CLOCK_MONOTONIC, &start) < 0)
        TFAIL("read host synchronization clock: %s", strerror(errno));
    uint64_t deadline = (uint64_t)start.tv_sec * 1000 + start.tv_nsec / 1000000
                        + 10u * vv_host_timeout_ms();
    for (;;) {
        VV_TRY(vv_host_sync_read(sync, 0));
        if (!memcmp(sync->data, first, strlen(first) + 1)) {
            if (matched)
                *matched = 0;
            return TEST_PASS;
        }
        if (second && !memcmp(sync->data, second, strlen(second) + 1)) {
            if (matched)
                *matched = 1;
            return TEST_PASS;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            TFAIL("read host synchronization clock: %s", strerror(errno));
        if ((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 >= deadline)
            TSKIP("host lifecycle acknowledgement unavailable");
        usleep(1000);
    }
}

#endif
