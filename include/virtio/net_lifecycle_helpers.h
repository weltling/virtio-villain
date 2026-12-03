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
    return vv_wait_used_one(vr, previous, head, NULL, vv_host_timeout_ms());
}

static inline test_result_t net_lifecycle_transmit_packed(struct virtio_dev *dev,
                                                          struct vring_packed *vr,
                                                          void *buffer,
                                                          uint16_t id)
{
    struct vring_packed_desc desc = {
        .addr = rig_virt_to_phys(buffer),
        .len = sizeof(struct virtio_net_hdr_mrg) + 60,
    };
    uint16_t head;
    uint8_t wrap;
    if (vring_packed_submit_chain(vr, &desc, 1, id, &head, &wrap) < 0)
        TFAIL("packed TX submission failed");
    virtio_pci_kick(dev, vr->queue);
    return vv_wait_used_one_packed(vr, head, wrap, id, NULL,
                                   vv_host_timeout_ms());
}

static inline test_result_t net_lifecycle_rx_payload(const uint8_t *buffer,
                                                      uint32_t len,
                                                      uint32_t number)
{
    if (len != sizeof(struct virtio_net_hdr_mrg) + 64)
        TFAIL("RX completion length %u, expected %zu",
              len, sizeof(struct virtio_net_hdr_mrg) + 64);
    uint8_t tag[22];
    memcpy(tag, "vv-rx-", 6);
    for (unsigned i = 0; i < 4; i++)
        tag[6 + i] = number >> (24 - 8 * i);
    memset(tag + 10, 0x42, 12);
    if (memcmp(buffer + len - sizeof(tag), tag, sizeof(tag)))
        TFAIL("RX packet sequence did not match %u", number);
    return TEST_PASS;
}

static inline void net_lifecycle_rx_post(struct virtio_dev *dev,
                                         struct vring *vr, uint16_t head,
                                         uint8_t *buffer)
{
    vv_desc(vr, head, buffer, PAGE_SIZE, VRING_DESC_F_WRITE, 0);
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
}

static inline test_result_t net_lifecycle_receive(struct vring *vr,
                                                  uint16_t previous,
                                                  uint16_t head,
                                                  uint8_t *buffer,
                                                  uint32_t number)
{
    uint32_t len;
    VV_TRY(vv_wait_used_one(vr, previous, head, &len, vv_host_timeout_ms()));
    return net_lifecycle_rx_payload(buffer, len, number);
}

static inline test_result_t net_lifecycle_reclaimed(const uint8_t *buffer)
{
    __sync_synchronize();
    for (unsigned i = 0; i < PAGE_SIZE; i++) {
        if (buffer[i] != 0xa5)
            TFAIL("reclaimed RX buffer changed at byte %u", i);
    }
    return TEST_PASS;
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
    for (unsigned i = 1; i <= vr->size; i++)
        VV_TRY(net_lifecycle_transmit(dev, vr, 1, completed + i));
    return TEST_PASS;
}

#endif
