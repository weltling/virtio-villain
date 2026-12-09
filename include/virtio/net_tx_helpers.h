/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_TX_HELPERS_H
#define VV_NET_TX_HELPERS_H

#include "virtio/net_rx_helpers.h"

#define NET_TX_HEADER sizeof(struct virtio_net_hdr_mrg)

/* Build the numbered frame that tx_frame() expects on the host. */
static inline void net_tx_frame(uint8_t *frame, uint32_t number, uint32_t length)
{
    memset(frame, 0xff, 6);
    memset(frame + 6, 0x02, 6);
    frame[12] = 0x88;
    frame[13] = 0xb5;
    memcpy(frame + 14, "vv-tx-", 6);
    for (unsigned i = 0; i < 4; i++)
        frame[20 + i] = number >> (24 - 8 * i);
    for (uint32_t i = 24; i < length; i++)
        frame[i] = (uint8_t)(number + i);
}

/* Return a zeroed header followed by a numbered frame in one page. */
static inline uint8_t *net_tx_packet(uint32_t number, uint32_t length)
{
    uint8_t *packet = rig_alloc_pages(1 + (NET_TX_HEADER + length) / PAGE_SIZE);
    net_tx_frame(packet + NET_TX_HEADER, number, length);
    return packet;
}

/* Wait until the host is ready to capture transmitted frames. */
static inline test_result_t net_tx_start(struct vv_host_sync *sync,
                                         const char *name)
{
    char token[64];
    snprintf(token, sizeof(token), "vv-%s-start", name);
    return vv_host_sync_wait(sync, token, NULL, NULL);
}

/* Require exactly count completions whose IDs are the offered heads. */
static inline test_result_t net_tx_complete(struct vring *vr, uint16_t previous,
                                            const uint16_t *heads, unsigned count)
{
    int complete = 0;
    for (int i = 0; i < vv_host_timeout_ms() && !complete; i++) {
        __sync_synchronize();
        uint16_t progress = vr->used->idx - previous;
        if (progress > count)
            TFAIL("TX queue %u used %u buffers, expected %u",
                  vr->queue, progress, count);
        if (progress == count)
            complete = 1;
        else
            usleep(1000);
    }
    if (!complete)
        TFAIL("TX queue %u completed %u of %u buffers", vr->queue,
              (uint16_t)(vr->used->idx - previous), count);
    uint64_t seen = 0;
    for (unsigned entry = 0; entry < count; entry++) {
        uint32_t id = vr->used->ring[(uint16_t)(previous + entry) % vr->size].id;
        unsigned match = 0;
        while (match < count && heads[match] != id)
            match++;
        if (match == count || (seen & (1ULL << match)))
            TFAIL("TX completion ID %u is unknown or repeated", id);
        seen |= 1ULL << match;
    }
    return TEST_PASS;
}

/* Ask the host to compare the frames it captured. */
static inline test_result_t net_tx_verify(struct vv_host_sync *sync,
                                          const char *name)
{
    char received[64], uncaptured[64];
    printf("vv-%s-sent\n", name);
    fflush(stdout);
    snprintf(received, sizeof(received), "vv-%s-received", name);
    snprintf(uncaptured, sizeof(uncaptured), "vv-%s-uncaptured", name);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, received, uncaptured, &matched));
    if (matched)
        TSKIP("host cannot capture transmitted frames");
    return TEST_PASS;
}

/* Offer numbered frames as descriptor pairs from base and notify. */
static inline void net_tx_offer(struct virtio_dev *dev, struct vring *vr,
                                uint16_t base, uint32_t first, unsigned count,
                                uint32_t length, uint16_t *heads)
{
    for (unsigned i = 0; i < count; i++) {
        uint8_t *packet = net_tx_packet(first + i, length);
        heads[i] = base + 2 * i;
        vv_desc(vr, heads[i], packet, NET_TX_HEADER, VRING_DESC_F_NEXT,
                heads[i] + 1);
        vv_desc(vr, heads[i] + 1, packet + NET_TX_HEADER, length, 0, 0);
    }
    vring_submit_batch(vr, heads, count);
    virtio_pci_kick(dev, vr->queue);
}

/* Transmit numbered frames as header and frame descriptor pairs. */
static inline test_result_t net_tx_frames(struct virtio_dev *dev, struct vring *vr,
                                          struct vv_host_sync *sync,
                                          const char *name, uint32_t first,
                                          unsigned count, uint32_t length)
{
    if (2u * count > vr->size || count > 64)
        TSKIP("TX queue too short for %u frames", count);
    VV_TRY(net_tx_start(sync, name));
    uint16_t heads[64];
    uint16_t previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, first, count, length, heads);
    VV_TRY(net_tx_complete(vr, previous, heads, count));
    return net_tx_verify(sync, name);
}

/* Transmit frame 1 with the given header and let the host compare it. */
static inline test_result_t net_tx_with_header(struct virtio_dev *dev,
                                               struct vring *vr,
                                               struct vv_host_sync *sync,
                                               const char *name,
                                               const struct virtio_net_hdr_mrg *header,
                                               uint32_t length)
{
    VV_TRY(net_tx_start(sync, name));
    uint8_t *packet = net_tx_packet(1, length);
    memcpy(packet, header, NET_TX_HEADER);
    uint16_t head = 0;
    vv_desc(vr, 0, packet, NET_TX_HEADER, VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, packet + NET_TX_HEADER, length, 0, 0);
    uint16_t previous = vr->used->idx;
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(net_tx_complete(vr, previous, &head, 1));
    return net_tx_verify(sync, name);
}

#define NET_MAX_QUEUES 16

/* Enable count queue pairs through the control queue (spec 5.1.6.5.5). */
static inline test_result_t net_ctrl_pairs(struct virtio_dev *dev,
                                           struct vring *ctrl, uint16_t pairs)
{
    struct virtio_net_ctrl_hdr *header = rig_alloc_pages(1);
    struct virtio_net_ctrl_mq_pairs *command = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    header->class = VIRTIO_NET_CTRL_MQ;
    header->command = VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET;
    command->virtqueue_pairs = pairs;
    *status = 0xff;
    vv_desc(ctrl, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ctrl, 1, command, sizeof(*command), VRING_DESC_F_NEXT, 2);
    vv_desc(ctrl, 2, status, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = ctrl->used->idx;
    vring_submit(ctrl, 0);
    virtio_pci_kick(dev, ctrl->queue);
    uint32_t length;
    VV_TRY(vv_wait_used_one(ctrl, previous, 0, &length, vv_host_timeout_ms()));
    if (length != 1 || *status != VIRTIO_NET_OK)
        TFAIL("VQ_PAIRS_SET acknowledgement length %u status %u",
              length, *status);
    return TEST_PASS;
}

/*
 * Reinitialize a device that offers two queue pairs and attach every
 * queue up to NET_MAX_QUEUES. Only the first pair is enabled until the
 * driver sends VQ_PAIRS_SET. The control queue is the last one.
 */
static inline test_result_t net_mq_attach(struct virtio_dev *dev,
                                          unsigned __int128 features,
                                          struct vring *queues, uint16_t *count)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_MQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        TSKIP("MQ control is unavailable");
    features |= (1ULL << VIRTIO_F_VERSION_1) | (1ULL << VIRTIO_NET_F_MQ) |
                (1ULL << VIRTIO_NET_F_CTRL_VQ);
    if (virtio_pci_init_features(dev, features) < 0)
        TFAIL("multiqueue feature negotiation failed");
    if (!dev->device_cfg || dev->device_cfg_length < 10 ||
        rig_mmio_read16((const volatile uint8_t *)dev->device_cfg + 8) < 2)
        TSKIP("device offers one queue pair");
    uint16_t total = dev->common->num_queues;
    if (total < 5 || total > NET_MAX_QUEUES)
        TSKIP("device exposes %u queues", total);
    for (uint16_t q = 0; q < total; q++) {
        dev->common->queue_select = q;
        __sync_synchronize();
        uint16_t size = dev->common->queue_size;
        if (size < 4)
            TSKIP("queue %u holds fewer than four descriptors", q);
        vring_alloc(&queues[q], size < 16 ? size : 16);
        vring_attach(dev, &queues[q], q);
    }
    dev->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();
    *count = total;
    return TEST_PASS;
}

/* Like net_mq_attach, then enable two queue pairs with VQ_PAIRS_SET. */
static inline test_result_t net_two_pairs(struct virtio_dev *dev,
                                          unsigned __int128 features,
                                          struct vring *queues, uint16_t *count)
{
    VV_TRY(net_mq_attach(dev, features, queues, count));
    return net_ctrl_pairs(dev, &queues[*count - 1], 2);
}

#endif
