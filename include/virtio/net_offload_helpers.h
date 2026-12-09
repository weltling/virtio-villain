/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_OFFLOAD_HELPERS_H
#define VV_NET_OFFLOAD_HELPERS_H

#include "virtio/net_tx_helpers.h"

/*
 * IPv4 and IPv6 TCP or UDP frames for offload tests, shared with
 * lib/python/virtio/net_offload.py. Payload byte i is i * 7 + 3, the
 * TCP sequence starts at 1000 and the transport checksum field holds
 * the pseudo header sum as spec 5.1.6.2 requires with NEEDS_CSUM.
 */
#define NET_OFFLOAD_ETH 14
#define NET_OFFLOAD_SEQ 1000u

static inline uint32_t net_csum_add(uint32_t sum, const uint8_t *data,
                                    uint32_t length)
{
    for (uint32_t i = 0; i + 1 < length; i += 2)
        sum += (uint32_t)data[i] << 8 | data[i + 1];
    if (length & 1)
        sum += (uint32_t)data[length - 1] << 8;
    return sum;
}

static inline uint16_t net_csum_fold(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)sum;
}

static inline void net_put16(uint8_t *at, uint16_t value)
{
    at[0] = value >> 8;
    at[1] = value & 0xff;
}

static inline void net_put32(uint8_t *at, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++)
        at[i] = value >> (24 - 8 * i);
}

/*
 * Build header plus frame in pages and return the frame length. ipv6
 * selects the network header and tcp the transport header. hdr_len is
 * left for the caller.
 */
static inline uint32_t net_offload_frame(uint8_t *packet, int ipv6, int tcp,
                                         uint32_t payload,
                                         struct virtio_net_hdr_mrg *header)
{
    uint8_t *frame = packet + NET_TX_HEADER;
    static const uint8_t destination[6] = {0x02, 0x56, 0x56, 0x56, 0x56, 0x0a};
    memcpy(frame, destination, 6);
    memset(frame + 6, 0x02, 6);
    net_put16(frame + 12, ipv6 ? 0x86dd : 0x0800);
    uint32_t ip_length = ipv6 ? 40 : 20;
    uint32_t l4_length = (tcp ? 20 : 8) + payload;
    uint8_t *ip = frame + NET_OFFLOAD_ETH;
    uint8_t *l4 = ip + ip_length;
    uint32_t pseudo;
    if (ipv6) {
        ip[0] = 0x60;
        net_put16(ip + 4, l4_length);
        ip[6] = tcp ? 6 : 17;
        ip[7] = 64;
        static const uint8_t source[16] = {0xfd, [15] = 1};
        static const uint8_t target[16] = {0xfd, [15] = 2};
        memcpy(ip + 8, source, 16);
        memcpy(ip + 24, target, 16);
        pseudo = net_csum_add(0, ip + 8, 32) + l4_length + ip[6];
    } else {
        ip[0] = 0x45;
        net_put16(ip + 2, ip_length + l4_length);
        net_put16(ip + 4, 0x1234);
        ip[8] = 64;
        ip[9] = tcp ? 6 : 17;
        static const uint8_t addresses[8] = {10, 0, 2, 15, 10, 0, 2, 2};
        memcpy(ip + 12, addresses, 8);
        net_put16(ip + 10, (uint16_t)~net_csum_fold(net_csum_add(0, ip, 20)));
        pseudo = net_csum_add(0, ip + 12, 8) + l4_length + ip[9];
    }
    net_put16(l4, 4000);
    net_put16(l4 + 2, 5000);
    if (tcp) {
        net_put32(l4 + 4, NET_OFFLOAD_SEQ);
        l4[12] = 5 << 4;
        l4[13] = 0x18;
        net_put16(l4 + 14, 0xffff);
    } else {
        net_put16(l4 + 4, l4_length);
    }
    uint8_t *data = l4 + (tcp ? 20 : 8);
    for (uint32_t i = 0; i < payload; i++)
        data[i] = (uint8_t)(i * 7 + 3);
    net_put16(l4 + (tcp ? 16 : 6), net_csum_fold(pseudo));
    memset(header, 0, sizeof(*header));
    header->flags = VIRTIO_NET_HDR_F_NEEDS_CSUM;
    header->csum_start = NET_OFFLOAD_ETH + ip_length;
    header->csum_offset = tcp ? 16 : 6;
    return NET_OFFLOAD_ETH + ip_length + l4_length;
}

/*
 * Transmit header and frame as a chain cut at page boundaries, wait for
 * the completion and let the host verify what it captured.
 */
static inline test_result_t net_offload_send(struct virtio_dev *dev,
                                             struct vring *vr,
                                             struct vv_host_sync *sync,
                                             const char *name, uint8_t *packet,
                                             const struct virtio_net_hdr_mrg *header,
                                             uint32_t frame)
{
    VV_TRY(net_tx_start(sync, name));
    memcpy(packet, header, NET_TX_HEADER);
    uint32_t total = NET_TX_HEADER + frame;
    uint16_t slot = 0;
    for (uint32_t offset = 0; offset < total; slot++) {
        uint32_t length = offset < NET_TX_HEADER ? NET_TX_HEADER :
                          PAGE_SIZE - offset % PAGE_SIZE;
        if (length > total - offset)
            length = total - offset;
        if (slot >= vr->size)
            TSKIP("TX queue too short for a %u byte frame", frame);
        offset += length;
        vv_desc(vr, slot, packet + offset - length, length,
                offset < total ? VRING_DESC_F_NEXT : 0, slot + 1);
    }
    uint16_t head = 0;
    uint16_t previous = vr->used->idx;
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(net_tx_complete(vr, previous, &head, 1));
    return net_tx_verify(sync, name);
}

#endif
