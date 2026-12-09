/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_NET_FILTER_HELPERS_H
#define VV_NET_FILTER_HELPERS_H

#include "virtio/feature_subset.h"
#include "virtio/net_rx_helpers.h"

/*
 * Receive filter rounds shared with lib/python/virtio/net_filter.py.
 * The host sends the frames of a round, then a sentinel frame to the
 * current device address that ends the round.
 */
#define NET_FILTER_SENTINEL 0xffff
#define NET_FILTER_BUFFERS 8

enum net_filter_expect {
    NET_DELIVER_MUST,
    NET_DELIVER_SHOULD,
    NET_DROP_SHOULD,
};

struct net_filter_case {
    uint32_t number;
    enum net_filter_expect expect;
};

static const uint8_t net_filter_device[6] = {0x02, 0x56, 0x56, 0x56, 0x56, 0x01};

/* Send a control command and return its acknowledgement status. */
static inline test_result_t net_ctrl_status(struct virtio_dev *dev,
                                            struct vring *ctrl, uint8_t class,
                                            uint8_t code, const void *data,
                                            uint32_t length, uint8_t *status)
{
    struct virtio_net_ctrl_hdr *header = rig_alloc_pages(1);
    uint8_t *payload = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);
    header->class = class;
    header->command = code;
    memcpy(payload, data, length);
    *ack = 0xff;
    vv_desc(ctrl, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ctrl, 1, payload, length, VRING_DESC_F_NEXT, 2);
    vv_desc(ctrl, 2, ack, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = ctrl->used->idx;
    vring_submit(ctrl, 0);
    virtio_pci_kick(dev, ctrl->queue);
    uint32_t used;
    VV_TRY(vv_wait_used_one(ctrl, previous, 0, &used, vv_host_timeout_ms()));
    if (used != 1)
        TFAIL("control class %u command %u used length %u", class, code, used);
    *status = *ack;
    return TEST_PASS;
}

/* Send a control command that must be acknowledged with VIRTIO_NET_OK. */
static inline test_result_t net_ctrl(struct virtio_dev *dev, struct vring *ctrl,
                                     uint8_t class, uint8_t code,
                                     const void *data, uint32_t length)
{
    uint8_t status;
    VV_TRY(net_ctrl_status(dev, ctrl, class, code, data, length, &status));
    if (status != VIRTIO_NET_OK)
        TFAIL("control class %u command %u status %u", class, code, status);
    return TEST_PASS;
}

static inline test_result_t net_ctrl_rx(struct virtio_dev *dev,
                                        struct vring *ctrl, uint8_t code,
                                        uint8_t on)
{
    return net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_RX, code, &on, 1);
}

/* Set the device address, then an unicast and multicast table. */
static inline test_result_t net_ctrl_mac_table(struct virtio_dev *dev,
                                               struct vring *ctrl,
                                               const uint8_t *unicast,
                                               uint32_t unicasts,
                                               const uint8_t *multicast,
                                               uint32_t multicasts)
{
    uint8_t table[2 * sizeof(uint32_t) + 16 * 6];
    if (unicasts + multicasts > 16)
        TFAIL("MAC table test data is too large");
    uint32_t offset = 0;
    memcpy(table + offset, &unicasts, sizeof(unicasts));
    offset += sizeof(unicasts);
    memcpy(table + offset, unicast, 6 * unicasts);
    offset += 6 * unicasts;
    memcpy(table + offset, &multicasts, sizeof(multicasts));
    offset += sizeof(multicasts);
    memcpy(table + offset, multicast, 6 * multicasts);
    offset += 6 * multicasts;
    return net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_MAC,
                    VIRTIO_NET_CTRL_MAC_TABLE_SET, table, offset);
}

/* Receive buffers that stay posted in slots 0 to 7 across rounds. */
struct net_filter_rx {
    struct net_rx_segment segments[NET_FILTER_BUFFERS];
    uint16_t seen;
    int posted;
};

/*
 * Announce a round, collect frames until the sentinel arrives and grade
 * each case. A missing MUST frame or sentinel is FAIL, a contrary
 * SHOULD outcome is REJECT.
 */
static inline test_result_t net_filter_round(struct virtio_dev *dev,
                                             struct vring *rx,
                                             struct net_filter_rx *state,
                                             const char *name, unsigned round,
                                             const struct net_filter_case *cases,
                                             unsigned count)
{
    if (!state->posted) {
        static const uint32_t lens[NET_FILTER_BUFFERS] = {
            1526, 1526, 1526, 1526, 1526, 1526, 1526, 1526,
        };
        if (rx->size < NET_FILTER_BUFFERS)
            TSKIP("receive queue holds fewer than %u buffers",
                  NET_FILTER_BUFFERS);
        net_rx_segments_alloc(state->segments, lens, NET_FILTER_BUFFERS);
        state->seen = rx->used->idx;
        for (uint16_t head = 0; head < NET_FILTER_BUFFERS; head++) {
            vv_desc(rx, head, state->segments[head].page,
                    state->segments[head].len, VRING_DESC_F_WRITE, 0);
            vring_submit(rx, head);
        }
        state->posted = 1;
    }
    virtio_pci_kick(dev, rx->queue);
    printf("vv-%s-round-%u-ready\n", name, round);
    fflush(stdout);

    uint32_t received = 0;
    int sentinel = 0;
    uint8_t *packet = rig_alloc_pages(1);
    for (int i = 0; i < 4 * vv_host_timeout_ms() && !sentinel; i++) {
        __sync_synchronize();
        while (state->seen != rx->used->idx && !sentinel) {
            struct vring_used_elem used =
                rx->used->ring[state->seen % rx->size];
            if (used.id >= NET_FILTER_BUFFERS)
                TFAIL("RX completion ID %u was not offered", used.id);
            struct net_rx_segment *segment = &state->segments[used.id];
            VV_TRY(net_rx_gather(segment, 1, used.len, packet));
            uint32_t number = net_rx_packet_number(packet, used.len);
            if (number == NET_FILTER_SENTINEL)
                sentinel = 1;
            else if (number && number <= 32)
                received |= 1u << (number - 1);
            memset(segment->page, NET_RX_GUARD, PAGE_SIZE);
            vring_submit(rx, used.id);
            state->seen++;
        }
        if (!sentinel)
            usleep(1000);
    }
    virtio_pci_kick(dev, rx->queue);
    if (!sentinel)
        TFAIL("round %u frame for the device address did not arrive", round);

    test_result_t verdict = TEST_PASS;
    for (unsigned i = 0; i < count; i++) {
        int got = !!(received & (1u << (cases[i].number - 1)));
        if (cases[i].expect == NET_DELIVER_MUST && !got)
            TFAIL("round %u frame %u was not delivered", round,
                  cases[i].number);
        if (cases[i].expect == NET_DELIVER_SHOULD && !got) {
            printf("vv-reject round %u frame %u was not delivered\n", round,
                   cases[i].number);
            verdict = TEST_REJECT;
        }
        if (cases[i].expect == NET_DROP_SHOULD && got) {
            printf("vv-reject round %u frame %u was delivered\n", round,
                   cases[i].number);
            verdict = TEST_REJECT;
        }
    }
    return verdict;
}

/* Keep the first FAIL and otherwise remember a REJECT. */
#define NET_FILTER_TRY(verdict, expression) do { \
    test_result_t _round = (expression); \
    if (_round != TEST_PASS && _round != TEST_REJECT) \
        return _round; \
    if (_round == TEST_REJECT) \
        (verdict) = TEST_REJECT; \
} while (0)

typedef test_result_t (*net_filter_fn)(struct virtio_dev *dev, struct vring *rx,
                                       struct vring *ctrl,
                                       struct net_filter_rx *state);

/* Run a filter check after the host is ready and the address is set. */
static inline test_result_t net_filter_run(struct virtio_dev *dev,
                                           struct vring *rx, struct vring *ctrl,
                                           const char *name,
                                           unsigned __int128 features,
                                           net_filter_fn fn)
{
    if ((vv_offered_features(dev) & features) != features)
        TSKIP("device does not offer the receive filter features");
    if (rx->queue != 0 || ctrl->size < 3)
        TSKIP("receiveq1 and the control queue are unavailable");
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS) {
        char token[64];
        snprintf(token, sizeof(token), "vv-%s-start", name);
        result = vv_host_sync_wait(&sync, token, NULL, NULL);
    }
    if (result == TEST_PASS)
        result = net_ctrl(dev, ctrl, VIRTIO_NET_CTRL_MAC,
                          VIRTIO_NET_CTRL_MAC_ADDR_SET, net_filter_device, 6);
    struct net_filter_rx state = {0};
    if (result == TEST_PASS)
        result = fn(dev, rx, ctrl, &state);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

#define NET_FILTER_FEATURES ((1ULL << VIRTIO_F_VERSION_1) | \
                             (1ULL << VIRTIO_NET_F_CTRL_VQ) | \
                             (1ULL << VIRTIO_NET_F_CTRL_RX) | \
                             (1ULL << VIRTIO_NET_F_CTRL_MAC_ADDR))

#endif
