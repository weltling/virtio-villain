/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_RX_HELPERS_H
#define VV_NET_RX_HELPERS_H

#include "virtio/net_lifecycle_helpers.h"

#define NET_RX_GUARD 0xa5

struct net_rx_segment {
    uint8_t *page;
    uint32_t len;
};

/* Each segment starts a poisoned page so writes past len are visible. */
static inline void net_rx_segments_alloc(struct net_rx_segment *segments,
                                         const uint32_t *lens, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        segments[i].page = rig_alloc_pages(1);
        segments[i].len = lens[i];
        memset(segments[i].page, NET_RX_GUARD, PAGE_SIZE);
    }
    __sync_synchronize();
}

static inline test_result_t net_rx_gather(const struct net_rx_segment *segments,
                                          unsigned count, uint32_t len,
                                          uint8_t *packet)
{
    uint32_t offset = 0;
    __sync_synchronize();
    for (unsigned i = 0; i < count; i++) {
        for (uint32_t byte = segments[i].len; byte < PAGE_SIZE; byte++) {
            if (segments[i].page[byte] != NET_RX_GUARD)
                TFAIL("RX segment %u written at byte %u past its %u byte length",
                      i, byte, segments[i].len);
        }
        uint32_t chunk = len - offset < segments[i].len ?
                         len - offset : segments[i].len;
        memcpy(packet + offset, segments[i].page, chunk);
        offset += chunk;
    }
    if (offset != len)
        TFAIL("RX length %u exceeds %u descriptor bytes", len, offset);
    return TEST_PASS;
}

static inline uint32_t net_rx_packet_number(const uint8_t *packet, uint32_t len)
{
    if (len < 16)
        return 0;
    const uint8_t *tag = packet + len - 16;
    return (uint32_t)tag[0] << 24 | (uint32_t)tag[1] << 16 |
           (uint32_t)tag[2] << 8 | tag[3];
}

/*
 * Header rules without negotiated offloads (spec 5.1.6.4.1). A zero
 * buffers count checks only the payload and leaves the header to tests
 * that target it.
 */
static inline test_result_t net_rx_check_packet(const uint8_t *packet,
                                                uint32_t len, uint32_t number,
                                                uint16_t buffers)
{
    struct virtio_net_hdr_mrg header;
    if (len < sizeof(header))
        TFAIL("RX length %u is shorter than the header", len);
    memcpy(&header, packet, sizeof(header));
    if (buffers && (header.flags || header.gso_type ||
                    header.num_buffers != buffers))
        TFAIL("RX header flags 0x%02x gso_type 0x%02x num_buffers %u, "
              "expected 0, 0 and %u", header.flags, header.gso_type,
              header.num_buffers, buffers);
    return net_lifecycle_rx_payload(packet, len, number);
}

static inline test_result_t net_rx_receive_chain(struct vring *vr,
                                                 uint16_t previous,
                                                 uint16_t head,
                                                 const struct net_rx_segment *segments,
                                                 unsigned count,
                                                 uint32_t number,
                                                 uint16_t buffers)
{
    uint32_t len;
    VV_TRY(vv_wait_used_one(vr, previous, head, &len, vv_host_timeout_ms()));
    uint8_t *packet = rig_alloc_pages(1);
    VV_TRY(net_rx_gather(segments, count, len, packet));
    return net_rx_check_packet(packet, len, number, buffers);
}

/* Wait for one packet merged across single descriptor buffers. */
static inline test_result_t net_rx_receive_merged(struct vring *vr,
                                                  uint16_t previous,
                                                  const struct net_rx_segment *buffers,
                                                  const uint16_t *heads,
                                                  unsigned count,
                                                  uint32_t *number)
{
    int complete = 0;
    for (int i = 0; i < vv_host_timeout_ms() && !complete; i++) {
        __sync_synchronize();
        uint16_t progress = vr->used->idx - previous;
        if (progress > count)
            TFAIL("merged RX used %u buffers, expected %u", progress, count);
        if (progress == count)
            complete = 1;
        else
            usleep(1000);
    }
    if (!complete)
        TFAIL("merged RX did not use %u buffers", count);

    uint8_t *packet = rig_alloc_pages(1);
    uint32_t total = 0;
    uint32_t seen = 0;
    for (unsigned entry = 0; entry < count; entry++) {
        struct vring_used_elem used =
            vr->used->ring[(uint16_t)(previous + entry) % vr->size];
        unsigned buffer = 0;
        while (buffer < count && heads[buffer] != used.id)
            buffer++;
        if (buffer == count || (seen & (1u << buffer)))
            TFAIL("merged RX used ID %u is unknown or repeated", used.id);
        seen |= 1u << buffer;
        if (used.len > buffers[buffer].len ||
            (entry + 1 < count && used.len != buffers[buffer].len))
            TFAIL("merged RX entry %u used %u of %u bytes",
                  entry, used.len, buffers[buffer].len);
        VV_TRY(net_rx_gather(&buffers[buffer], 1, used.len, packet + total));
        total += used.len;
    }
    *number = net_rx_packet_number(packet, total);
    return net_rx_check_packet(packet, total, *number, count);
}

typedef test_result_t (*net_rx_check_fn)(struct virtio_dev *dev,
                                         struct vring *vr,
                                         struct vv_host_sync *sync);

static inline test_result_t net_rx_with_sync(struct virtio_dev *dev,
                                             struct vring *vr,
                                             net_rx_check_fn check)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

/* Offer head, have the host inject packet 1 and wait until it was sent. */
static inline test_result_t net_rx_offer_and_inject(struct virtio_dev *dev,
                                                    struct vring *vr,
                                                    uint16_t head,
                                                    struct vv_host_sync *sync,
                                                    const char *name)
{
    char token[64];
    snprintf(token, sizeof(token), "vv-%s-start", name);
    VV_TRY(vv_host_sync_wait(sync, token, NULL, NULL));
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    printf("vv-%s-ready\n", name);
    fflush(stdout);
    snprintf(token, sizeof(token), "vv-%s-injected", name);
    return vv_host_sync_wait(sync, token, NULL, NULL);
}

/* Wait for the completion of one injected packet, if the device uses it. */
static inline test_result_t net_rx_settle(struct vring *vr, uint16_t previous,
                                          int *used,
                                          struct vring_used_elem *element)
{
    *used = 0;
    *element = (struct vring_used_elem){0};
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        __sync_synchronize();
        uint16_t progress = vr->used->idx - previous;
        if (progress > 1)
            TFAIL("RX queue used %u buffers for one packet", progress);
        if (progress == 1 && !*used) {
            *element = vr->used->ring[previous % vr->size];
            *used = 1;
        }
        usleep(1000);
    }
    return TEST_PASS;
}

static inline test_result_t net_rx_untouched(const uint8_t *page, uint32_t from,
                                             const char *what)
{
    __sync_synchronize();
    for (uint32_t byte = from; byte < PAGE_SIZE; byte++) {
        if (page[byte] != NET_RX_GUARD)
            TFAIL("%s written at byte %u", what, byte);
    }
    return TEST_PASS;
}

#endif
