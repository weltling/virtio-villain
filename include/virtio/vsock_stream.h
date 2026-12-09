/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_VSOCK_STREAM_H
#define VV_VSOCK_STREAM_H

#include "virtio/host_sync.h"

#define VSOCK_HOST_CID 2
#define VSOCK_RX_CAPACITY 4096

struct vsock_stream {
    struct virtio_dev *dev;
    struct vring *rx;
    struct vring *tx;
    uint64_t cid;
    uint32_t host_port;
    uint32_t guest_port;
    uint16_t rx_completed;
    uint16_t tx_completed;
    uint8_t *buffer;
    uint32_t received;
};

/* Read guest_cid and post the first receive buffer. */
static inline test_result_t vsock_stream_open(struct vsock_stream *stream,
                                              struct virtio_dev *dev,
                                              struct vring *rx,
                                              struct vring *tx)
{
    if (!dev->device_cfg || dev->device_cfg_length < 8)
        TFAIL("vsock guest CID configuration unavailable");
    stream->dev = dev;
    stream->rx = rx;
    stream->tx = tx;
    uint8_t generation;
    do {
        generation = dev->common->config_generation;
        __sync_synchronize();
        uint32_t low = rig_mmio_read32(dev->device_cfg);
        uint32_t high = rig_mmio_read32((volatile char *)dev->device_cfg + 4);
        stream->cid = (uint64_t)high << 32 | low;
        __sync_synchronize();
    } while (generation != dev->common->config_generation);
    if (stream->cid <= 2 || stream->cid == UINT32_MAX)
        TFAIL("invalid guest vsock CID %llu",
              (unsigned long long)stream->cid);
    stream->rx_completed = rx->used->idx;
    stream->tx_completed = tx->used->idx;
    stream->buffer = rig_alloc_pages(1);
    struct vring *ring = stream->rx;
    uint16_t head = stream->rx_completed % ring->size;
    vv_desc(ring, head, stream->buffer, VSOCK_RX_CAPACITY,
            VRING_DESC_F_WRITE, 0);
    vring_submit(ring, head);
    virtio_pci_kick(dev, ring->queue);
    return TEST_PASS;
}

static inline test_result_t vsock_stream_send(struct vsock_stream *stream,
                                              uint16_t type, uint16_t op,
                                              uint32_t buf_alloc,
                                              const void *data, uint32_t length)
{
    struct vring *ring = stream->tx;
    uint16_t completed = stream->tx_completed;
    uint16_t head = completed % ring->size;
    struct virtio_vsock_hdr *packet = rig_alloc_pages(1);
    packet->src_cid = stream->cid;
    packet->dst_cid = VSOCK_HOST_CID;
    packet->src_port = stream->guest_port;
    packet->dst_port = stream->host_port;
    packet->type = type;
    packet->op = op;
    packet->len = length;
    packet->buf_alloc = buf_alloc;
    packet->fwd_cnt = stream->received;
    if (length)
        memcpy(packet + 1, data, length);
    vv_desc(ring, head, packet, sizeof(*packet) + length, 0, 0);
    __sync_synchronize();
    vring_submit(ring, head);
    virtio_pci_kick(stream->dev, ring->queue);
    VV_TRY(vv_wait_used_one(ring, completed, head, NULL,
                            4 * vv_host_timeout_ms()));
    stream->tx_completed = completed + 1;
    return TEST_PASS;
}

/*
 * Wait up to timeout_ms for the next packet in stream->buffer and
 * check its addressing. Return TEST_REJECT when nothing arrived.
 */
static inline test_result_t vsock_stream_receive(struct vsock_stream *stream,
                                                 int timeout_ms)
{
    struct vring *ring = stream->rx;
    uint16_t completed = stream->rx_completed;
    for (int elapsed = 0; elapsed < timeout_ms; elapsed++) {
        __sync_synchronize();
        if (ring->used->idx != completed) {
            struct vring_used_elem used = ring->used->ring[completed % ring->size];
            if ((uint16_t)(ring->used->idx - completed) != 1 ||
                used.id != completed % ring->size)
                TFAIL("unexpected vsock RX completion or descriptor ID");
            if (used.len < sizeof(struct virtio_vsock_hdr) ||
                used.len > VSOCK_RX_CAPACITY)
                TFAIL("invalid vsock RX completion length %u", used.len);
            struct virtio_vsock_hdr *packet = (void *)stream->buffer;
            if (packet->src_cid != VSOCK_HOST_CID ||
                packet->dst_cid != stream->cid ||
                packet->src_port != stream->host_port ||
                packet->dst_port != stream->guest_port ||
                packet->len != used.len - sizeof(*packet))
                TFAIL("vsock packet op %u from %llu:%u to %llu:%u length %u "
                      "with used length %u", packet->op,
                      (unsigned long long)packet->src_cid, packet->src_port,
                      (unsigned long long)packet->dst_cid, packet->dst_port,
                      packet->len, used.len);
            stream->rx_completed = completed + 1;
            return TEST_PASS;
        }
        usleep(1000);
    }
    return TEST_REJECT;
}

/* Hand the receive buffer back after the caller read the packet. */
static inline void vsock_stream_repost(struct vsock_stream *stream)
{
    struct vring *ring = stream->rx;
    uint16_t head = stream->rx_completed % ring->size;
    memset(stream->buffer, 0, VSOCK_RX_CAPACITY);
    vv_desc(ring, head, stream->buffer, VSOCK_RX_CAPACITY,
            VRING_DESC_F_WRITE, 0);
    __sync_synchronize();
    vring_submit(ring, head);
    virtio_pci_kick(stream->dev, ring->queue);
}

#endif
