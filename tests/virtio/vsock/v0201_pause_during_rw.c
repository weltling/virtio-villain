/* SPDX-License-Identifier: Apache-2.0 */
/* V0201: Verify bidirectional stream data across a host pause. */
#include "virtio/host_sync.h"

#define HOST_PORT 52001
#define GUEST_PORT 52002
#define RX_CAPACITY 4096

struct stream {
    struct virtio_dev *pci;
    struct virtio_mmio_dev *mmio;
    struct vring *rx;
    struct vring *tx;
    uint64_t cid;
    uint16_t rx_completed;
    uint16_t tx_completed;
    uint8_t *buffer;
    uint32_t received;
    uint32_t peer_credit;
};

static void kick(struct stream *stream, uint16_t queue)
{
    if (stream->pci)
        virtio_pci_kick(stream->pci, queue);
    else
        virtio_mmio_kick(stream->mmio, queue);
}

static test_result_t send_packet(struct stream *stream, uint16_t operation,
                                  const char *data)
{
    struct vring *ring = stream->tx;
    uint16_t completed = stream->tx_completed;
    uint16_t head = completed % ring->size;
    size_t length = data ? strlen(data) : 0;
    struct virtio_vsock_hdr *packet = rig_alloc_pages(1);
    packet->src_cid = stream->cid;
    packet->dst_cid = 2;
    packet->src_port = GUEST_PORT;
    packet->dst_port = HOST_PORT;
    packet->type = VIRTIO_VSOCK_TYPE_STREAM;
    packet->op = operation;
    packet->len = length;
    packet->buf_alloc = RX_CAPACITY;
    packet->fwd_cnt = stream->received;
    if (length)
        memcpy(packet + 1, data, length);
    __sync_synchronize();
    if (ring->used->idx != completed || ring->avail->idx != completed)
        TFAIL("unexpected vsock TX progress before submission");
    vv_desc(ring, head, packet, sizeof(*packet) + length, 0, 0);
    vring_submit(ring, head);
    kick(stream, 1);
    for (int elapsed = 0; elapsed < 4 * vv_host_timeout_ms(); elapsed++) {
        __sync_synchronize();
        if (ring->used->idx != completed) {
            uint16_t expected = completed + 1;
            if (ring->used->idx != expected ||
                ring->used->ring[completed % ring->size].id != head)
                TFAIL("unexpected vsock TX completion or descriptor ID");
            stream->tx_completed = expected;
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("vsock TX did not complete");
}

static test_result_t post_receive(struct stream *stream)
{
    struct vring *ring = stream->rx;
    uint16_t completed = stream->rx_completed;
    __sync_synchronize();
    if (ring->used->idx != completed || ring->avail->idx != completed)
        TFAIL("unexpected vsock RX progress before submission");
    memset(stream->buffer, 0, RX_CAPACITY);
    uint16_t head = completed % ring->size;
    vv_desc(ring, head, stream->buffer, RX_CAPACITY, VRING_DESC_F_WRITE, 0);
    vring_submit(ring, head);
    kick(stream, 0);
    return TEST_PASS;
}

static test_result_t receive_packet(struct stream *stream)
{
    struct vring *ring = stream->rx;
    uint16_t completed = stream->rx_completed;
    for (int elapsed = 0; elapsed < 4 * vv_host_timeout_ms(); elapsed++) {
        __sync_synchronize();
        if (ring->used->idx != completed) {
            uint16_t expected = completed + 1;
            struct vring_used_elem used = ring->used->ring[completed % ring->size];
            if (ring->used->idx != expected || used.id != completed % ring->size)
                TFAIL("unexpected vsock RX completion or descriptor ID");
            if (used.len < sizeof(struct virtio_vsock_hdr) ||
                used.len > RX_CAPACITY)
                TFAIL("invalid vsock RX completion length %u", used.len);
            struct virtio_vsock_hdr *packet = (void *)stream->buffer;
            if (packet->src_cid != 2 || packet->dst_cid != stream->cid ||
                packet->src_port != HOST_PORT || packet->dst_port != GUEST_PORT ||
                packet->type != VIRTIO_VSOCK_TYPE_STREAM || packet->flags ||
                packet->len != used.len - sizeof(*packet))
                TFAIL("invalid vsock peer packet");
            stream->peer_credit = packet->buf_alloc;
            stream->rx_completed = expected;
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("vsock peer did not respond");
}

static test_result_t receive_expected(struct stream *stream, uint16_t operation,
                                       const char *data)
{
    size_t length = data ? strlen(data) : 0;
    size_t offset = 0;
    for (unsigned packets = 0; packets < 32; packets++) {
        VV_TRY(receive_packet(stream));
        struct virtio_vsock_hdr *packet = (void *)stream->buffer;
        if (packet->op == VIRTIO_VSOCK_OP_CREDIT_REQUEST ||
            packet->op == VIRTIO_VSOCK_OP_CREDIT_UPDATE) {
            if (packet->len)
                TFAIL("vsock credit packet carried data");
            if (packet->op == VIRTIO_VSOCK_OP_CREDIT_REQUEST)
                VV_TRY(send_packet(stream, VIRTIO_VSOCK_OP_CREDIT_UPDATE, NULL));
        } else {
            if (packet->op != operation || packet->len > length - offset)
                TFAIL("unexpected vsock peer operation or payload length");
            if (packet->len &&
                memcmp(packet + 1, data + offset, packet->len))
                TFAIL("vsock peer data mismatch");
            offset += packet->len;
            stream->received += packet->len;
            if (offset == length) {
                VV_TRY(post_receive(stream));
                return TEST_PASS;
            }
        }
        VV_TRY(post_receive(stream));
    }
    TFAIL("too many vsock packets without the expected peer data");
}

static test_result_t exchange(struct stream *stream, const char *out,
                               const char *in)
{
    if (stream->peer_credit < strlen(out))
        TFAIL("vsock peer did not grant enough stream credit");
    VV_TRY(send_packet(stream, VIRTIO_VSOCK_OP_RW, out));
    return receive_expected(stream, VIRTIO_VSOCK_OP_RW, in);
}

static test_result_t pause_stream(struct stream *stream, struct vv_host_sync *sync)
{
    if (stream->cid <= 2 || stream->cid == UINT64_MAX)
        TFAIL("invalid guest vsock CID");
    stream->rx_completed = stream->rx->used->idx;
    stream->tx_completed = stream->tx->used->idx;
    stream->buffer = rig_alloc_pages(1);
    VV_TRY(post_receive(stream));
    if (stream->mmio)
        puts("vv-mmio-ready");
    puts("vv-v0201-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-v0201-listening",
                            "vv-v0201-unavailable", &matched));
    if (matched)
        TSKIP("host vsock listener unavailable");
    VV_TRY(send_packet(stream, VIRTIO_VSOCK_OP_REQUEST, NULL));
    VV_TRY(receive_expected(stream, VIRTIO_VSOCK_OP_RESPONSE, NULL));
    VV_TRY(exchange(stream, "vv-v0201-guest-before\n", "vv-v0201-host-before\n"));
    puts("vv-v0201-before-pause");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-v0201-resumed", NULL, NULL));
    VV_TRY(exchange(stream, "vv-v0201-guest-after\n", "vv-v0201-host-after\n"));
    puts("vv-v0201-peer-verified");
    fflush(stdout);
    return vv_host_sync_wait(sync, "vv-v0201-verified", NULL, NULL);
}

static test_result_t test_vsock_pause(struct virtio_dev *dev,
                                      struct vring *rx, struct vring *tx)
{
    if (!dev->device_cfg || dev->device_cfg_length < 8)
        TFAIL("vsock guest CID configuration unavailable");
    struct stream stream = {.pci = dev, .rx = rx, .tx = tx};
    uint8_t generation;
    do {
        generation = dev->common->config_generation;
        __sync_synchronize();
        uint32_t low = rig_mmio_read32(dev->device_cfg);
        uint32_t high = rig_mmio_read32((volatile char *)dev->device_cfg + 4);
        stream.cid = (uint64_t)high << 32 | low;
        __sync_synchronize();
    } while (generation != dev->common->config_generation);
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = pause_stream(&stream, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

static test_result_t test_vsock_pause_mmio(struct virtio_mmio_dev *dev)
{
    if (virtio_mmio_init(dev) < 0)
        TFAIL("MMIO vsock feature negotiation failed");
    struct vring rx, tx, event;
    VV_TRY(mmio_attach_queue(dev, &rx, 0));
    VV_TRY(mmio_attach_queue(dev, &tx, 1));
    VV_TRY(mmio_attach_queue(dev, &event, 2));
    mmio_write32(dev, VIRTIO_MMIO_STATUS,
                 mmio_read32(dev, VIRTIO_MMIO_STATUS)
                 | VIRTIO_MMIO_STATUS_DRIVER_OK);
    struct stream stream = {.mmio = dev, .rx = &rx, .tx = &tx};
    uint32_t generation;
    do {
        generation = mmio_read32(dev, VIRTIO_MMIO_CONFIG_GENERATION);
        uint32_t low = mmio_read32(dev, VIRTIO_MMIO_CONFIG);
        uint32_t high = mmio_read32(dev, VIRTIO_MMIO_CONFIG + 4);
        stream.cid = (uint64_t)high << 32 | low;
    } while (generation != mmio_read32(dev, VIRTIO_MMIO_CONFIG_GENERATION));
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = pause_stream(&stream, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_CONTROL_Q(V0201, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_pause,
                        "Vsock peer verifies stream data across pause",
                        VIRTIO_SPEC_V1_2, "5.10.6", 1);

REGISTER_MMIO_VARIANT(V0201, 19, test_vsock_pause_mmio);
