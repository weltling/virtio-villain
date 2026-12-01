/* SPDX-License-Identifier: Apache-2.0 */
#include "villain/vring.h"
#include "rig/util.h"

#include <string.h>
#include <unistd.h>

int vring_alloc(struct vring *vr, uint16_t size)
{
    vr->size = size;
    vr->free_head = 0;

    vr->desc = rig_alloc_pages(1);
    vr->avail = rig_alloc_pages(1);
    vr->used = rig_alloc_pages(1);

    vr->desc_phys = rig_virt_to_phys(vr->desc);
    vr->avail_phys = rig_virt_to_phys(vr->avail);
    vr->used_phys = rig_virt_to_phys(vr->used);

    return 0;
}

void vring_prepare(struct virtio_dev *dev, struct vring *vr, uint16_t queue)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    vr->queue = queue;
    cfg->queue_select = queue;
    __sync_synchronize();
    cfg->queue_size = vr->size;
    virtio_store64(&cfg->queue_desc, vr->desc_phys);
    virtio_store64(&cfg->queue_avail, vr->avail_phys);
    virtio_store64(&cfg->queue_used, vr->used_phys);
    cfg->queue_msix_vector = 0xffff;
    // The harness polls the used ring, so tell the device never to raise
    // a used buffer interrupt. Otherwise a device the kernel bound with
    // no matching driver storms the shared INTx line into "nobody cared".
    vr->avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
    __sync_synchronize();
}

void vring_attach(struct virtio_dev *dev, struct vring *vr, uint16_t queue)
{
    vring_prepare(dev, vr, queue);
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    cfg->queue_enable = 1;
    __sync_synchronize();
}

void vring_submit(struct vring *vr, uint16_t head)
{
    vring_submit_batch(vr, &head, 1);
}

void vring_submit_batch(struct vring *vr, const uint16_t *heads,
                        unsigned count)
{
    uint16_t idx = vr->avail->idx;

    for (unsigned i = 0; i < count; i++)
        vr->avail->ring[(idx + i) % vr->size] = heads[i];
    __sync_synchronize();
    vr->avail->idx = idx + count;
    __sync_synchronize();
}

uint16_t vring_avail_event(const struct vring *vr)
{
    const uint16_t *avail_event =
        (const uint16_t *)&vr->used->ring[vr->size];

    __sync_synchronize();
    return *avail_event;
}

bool vring_need_event(uint16_t event_idx, uint16_t new_idx,
                      uint16_t old_idx)
{
    return (uint16_t)(new_idx - event_idx - 1) <
           (uint16_t)(new_idx - old_idx);
}

int vring_poll_used(struct vring *vr, uint32_t *id, uint32_t *len,
                    int timeout_ms)
{
    static uint16_t last_used_idx = 0;

    for (int i = 0; i < timeout_ms; i++) {
        __sync_synchronize();
        if (vr->used->idx != last_used_idx) {
            uint16_t slot = last_used_idx % vr->size;
            if (id) *id = vr->used->ring[slot].id;
            if (len) *len = vr->used->ring[slot].len;
            last_used_idx++;
            return 0;
        }
        usleep(1000);
    }
    return -1;
}

void vring_raw_set_desc(struct vring *vr, uint16_t slot,
                        uint64_t addr, uint32_t len,
                        uint16_t flags, uint16_t next)
{
    vr->desc[slot].addr = addr;
    vr->desc[slot].len = len;
    vr->desc[slot].flags = flags;
    vr->desc[slot].next = next;
}

void vring_raw_set_avail(struct vring *vr, uint16_t slot, uint16_t val)
{
    vr->avail->ring[slot] = val;
}

void vring_raw_set_avail_idx(struct vring *vr, uint16_t idx)
{
    __sync_synchronize();
    vr->avail->idx = idx;
    __sync_synchronize();
}
