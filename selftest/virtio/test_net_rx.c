/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>

#include "virtio/net_rx_helpers.h"

int vv_wait_scale = 1;

int __wrap_usleep(useconds_t interval)
{
    (void)interval;
    return 0;
}

static void build_packet(uint8_t *packet, uint32_t number, uint16_t buffers)
{
    memset(packet, 0, sizeof(struct virtio_net_hdr_mrg) + 64);
    ((struct virtio_net_hdr_mrg *)packet)->num_buffers = buffers;
    uint8_t *tag = packet + sizeof(struct virtio_net_hdr_mrg) + 64 - 22;
    memcpy(tag, "vv-rx-", 6);
    for (unsigned i = 0; i < 4; i++)
        tag[6 + i] = number >> (24 - 8 * i);
    memset(tag + 10, 0x42, 12);
}

static void check_chain(void)
{
    static const uint32_t lens[] = {5, 9, 1512};
    struct net_rx_segment segments[3];
    uint8_t packet[76], gathered[PAGE_SIZE];
    build_packet(packet, 3, 1);
    net_rx_segments_alloc(segments, lens, 3);
    memcpy(segments[0].page, packet, 5);
    memcpy(segments[1].page, packet + 5, 9);
    memcpy(segments[2].page, packet + 14, 62);
    assert(net_rx_gather(segments, 3, 76, gathered) == TEST_PASS);
    assert(!memcmp(gathered, packet, 76));
    assert(net_rx_check_packet(gathered, 76, 3, 1) == TEST_PASS);
    assert(net_rx_check_packet(gathered, 76, 4, 0) == TEST_FAIL);
    assert(net_rx_gather(segments, 3, 1527, gathered) == TEST_FAIL);
    segments[1].page[9] ^= 1;
    assert(net_rx_gather(segments, 3, 76, gathered) == TEST_FAIL);
}

static void check_header(void)
{
    uint8_t packet[76];
    build_packet(packet, 5, 0xffff);
    assert(net_rx_check_packet(packet, 76, 5, 0) == TEST_PASS);
    assert(net_rx_check_packet(packet, 76, 5, 1) == TEST_FAIL);
    build_packet(packet, 5, 1);
    packet[0] = 2;
    assert(net_rx_check_packet(packet, 76, 5, 1) == TEST_FAIL);
}

static test_result_t merged(const uint32_t *used_lens, const uint16_t *ids,
                            uint16_t progress, uint32_t *number)
{
    static const uint32_t lens[] = {32, 32, 32};
    static const uint16_t heads[] = {7, 0, 1};
    struct net_rx_segment buffers[3];
    uint8_t packet[76];
    struct vring vr = {.used = rig_alloc_pages(1), .size = 8};
    build_packet(packet, 9, 3);
    net_rx_segments_alloc(buffers, lens, 3);
    memcpy(buffers[0].page, packet, 32);
    memcpy(buffers[1].page, packet + 32, 32);
    memcpy(buffers[2].page, packet + 64, 12);
    for (unsigned i = 0; i < 3; i++)
        vr.used->ring[(7 + i) % 8] = (struct vring_used_elem){
            .id = ids[i], .len = used_lens[i],
        };
    vr.used->idx = 7 + progress;
    return net_rx_receive_merged(&vr, 7, buffers, heads, 3, number);
}

static void check_merged(void)
{
    static const uint32_t full[] = {32, 32, 12};
    static const uint32_t short_first[] = {30, 32, 14};
    static const uint16_t ordered[] = {7, 0, 1};
    static const uint16_t repeated[] = {7, 7, 1};
    uint32_t number = 0;
    assert(merged(full, ordered, 3, &number) == TEST_PASS && number == 9);
    assert(merged(short_first, ordered, 3, &number) == TEST_FAIL);
    assert(merged(full, repeated, 3, &number) == TEST_FAIL);
    assert(merged(full, ordered, 4, &number) == TEST_FAIL);
    assert(merged(full, ordered, 2, &number) == TEST_FAIL);
}

int main(void)
{
    check_chain();
    check_header();
    check_merged();
    return 0;
}
