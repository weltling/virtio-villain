/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_LIFECYCLE_HELPERS_H
#define VV_NET_LIFECYCLE_HELPERS_H

#include "virtio/host_sync.h"

static inline void *net_lifecycle_frame(uint8_t number)
{
    struct virtio_net_hdr_mrg *header = rig_alloc_pages(1);
    uint8_t *frame = (uint8_t *)(header + 1);
    memset(frame, 0xff, 6);
    memset(frame + 6, 0x02, 6);
    frame[12] = 0x88;
    frame[13] = 0xb5;
    memset(frame + 14, number, 46);
    return header;
}

static inline test_result_t net_lifecycle_transmit(struct virtio_dev *dev,
                                                   struct vring *vr,
                                                   uint16_t head,
                                                   uint16_t previous)
{
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        __sync_synchronize();
        uint16_t actual = vr->used->idx;
        if (actual != previous) {
            uint16_t expected = previous + 1;
            if (actual != expected)
                TFAIL("TX used index %u, expected %u", actual, expected);
            uint32_t id = vr->used->ring[previous % vr->size].id;
            if (id != head)
                TFAIL("TX completion ID %u, expected %u", id, head);
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("TX did not complete after used index %u", previous);
}

static inline test_result_t net_lifecycle_prime(struct virtio_dev *dev,
                                                struct vring *vr)
{
    if (vr->size < 2)
        TSKIP("TX queue requires two descriptors");
    for (uint16_t head = 0; head < 2; head++)
        vv_desc(vr, head, net_lifecycle_frame(head + 1),
                sizeof(struct virtio_net_hdr_mrg) + 60, 0, 0);
    for (unsigned i = 0; i <= vr->size; i++)
        VV_TRY(net_lifecycle_transmit(dev, vr, 0, i));
    /* Consumed slots are not offered again until idx advances. */
    for (uint16_t i = 0; i < vr->size; i++)
        vring_raw_set_avail(vr, i, 1);
    __sync_synchronize();
    return TEST_PASS;
}

static inline test_result_t net_lifecycle_finish(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    uint16_t completed = vr->size + 1;
    __sync_synchronize();
    if (vr->used->idx != completed)
        TFAIL("idle TX used index %u after lifecycle action, expected %u",
              vr->used->idx, completed);
    for (uint16_t i = 0; i < vr->size; i++) {
        if (vr->used->ring[i].id != 0)
            TFAIL("TX replay after lifecycle action at used slot %u: ID %u",
                  i, vr->used->ring[i].id);
    }
    uint8_t status = dev->common->device_status;
    if (!(status & VIRTIO_STATUS_DRIVER_OK) ||
        (status & (VIRTIO_STATUS_FAILED | VIRTIO_STATUS_NEEDS_RESET)))
        TFAIL("net device status 0x%02x after lifecycle action", status);
    VV_TRY(net_lifecycle_transmit(dev, vr, 1, completed));
    for (uint16_t i = 0; i < vr->size; i++) {
        uint32_t expected = i == completed % vr->size ? 1 : 0;
        if (vr->used->ring[i].id != expected)
            TFAIL("TX used slot %u changed: ID %u, expected %u",
                  i, vr->used->ring[i].id, expected);
    }
    return TEST_PASS;
}

#endif
