/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0202: The device never sends more stream data than the guest granted.
 *
 * Spec 5.10.6.3.2: VIRTIO_VSOCK_OP_RW data packets MUST only be
 * transmitted when the peer has sufficient free buffer space, and all
 * packets of a stream MUST carry valid buf_alloc and fwd_cnt. Connect
 * with buf_alloc 64 while the host peer sends 200 bytes. The guest
 * grants 64 more bytes only after it has received the previous grant
 * and a quiet period has passed. The data must arrive unchanged.
 */
#include "virtio/vsock_stream.h"

#define V0202_GRANT 64
#define V0202_LENGTH 200

/* Every CREDIT_UPDATE grants V0202_GRANT bytes past what was received. */
static test_result_t grant(struct vsock_stream *stream, uint32_t *granted)
{
    *granted = stream->received + V0202_GRANT;
    return vsock_stream_send(stream, VIRTIO_VSOCK_TYPE_STREAM,
                             VIRTIO_VSOCK_OP_CREDIT_UPDATE, V0202_GRANT,
                             NULL, 0);
}

static test_result_t receive_all(struct vsock_stream *stream)
{
    uint8_t expected[V0202_LENGTH];
    for (unsigned i = 0; i < V0202_LENGTH; i++)
        expected[i] = (uint8_t)('a' + i % 26);
    uint32_t granted = V0202_GRANT;
    while (stream->received < V0202_LENGTH) {
        /* Once the grant is used up, stay quiet briefly before granting more. */
        int exhausted = stream->received == granted;
        test_result_t result = vsock_stream_receive(
            stream, exhausted ? 300 : 4 * vv_host_timeout_ms());
        if (result == TEST_REJECT) {
            if (exhausted) {
                VV_TRY(grant(stream, &granted));
                continue;
            }
            TFAIL("host data stopped after %u of %u bytes with %u granted",
                  stream->received, V0202_LENGTH, granted);
        }
        VV_TRY(result);
        struct virtio_vsock_hdr *packet = (void *)stream->buffer;
        uint16_t op = packet->op;
        uint32_t length = packet->len;
        if (packet->fwd_cnt != 0)
            TFAIL("peer fwd_cnt %u although the guest sent no data",
                  packet->fwd_cnt);
        if (op == VIRTIO_VSOCK_OP_RW) {
            if (stream->received + length > granted)
                TFAIL("device sent %u bytes with %u of %u granted bytes used",
                      length, stream->received, granted);
            if (stream->received + length > V0202_LENGTH ||
                memcmp(packet + 1, expected + stream->received, length))
                TFAIL("vsock data at offset %u differs", stream->received);
            stream->received += length;
        } else if (op != VIRTIO_VSOCK_OP_CREDIT_UPDATE &&
                   op != VIRTIO_VSOCK_OP_CREDIT_REQUEST) {
            TFAIL("unexpected vsock op %u during the transfer", op);
        }
        vsock_stream_repost(stream);
        if (op == VIRTIO_VSOCK_OP_CREDIT_REQUEST)
            VV_TRY(grant(stream, &granted));
    }
    return TEST_PASS;
}

static test_result_t transfer(struct vsock_stream *stream,
                              struct vv_host_sync *sync)
{
    puts("vv-v0202-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-v0202-listening",
                             "vv-v0202-unavailable", &matched));
    if (matched)
        TSKIP("host vsock listener unavailable");
    VV_TRY(vsock_stream_send(stream, VIRTIO_VSOCK_TYPE_STREAM,
                             VIRTIO_VSOCK_OP_REQUEST, V0202_GRANT, NULL, 0));
    for (;;) {
        test_result_t result = vsock_stream_receive(stream,
                                                    4 * vv_host_timeout_ms());
        if (result == TEST_REJECT)
            TFAIL("no response to the connection request");
        VV_TRY(result);
        struct virtio_vsock_hdr *packet = (void *)stream->buffer;
        uint16_t op = packet->op;
        vsock_stream_repost(stream);
        if (op == VIRTIO_VSOCK_OP_RESPONSE)
            break;
        if (op != VIRTIO_VSOCK_OP_CREDIT_UPDATE &&
            op != VIRTIO_VSOCK_OP_CREDIT_REQUEST)
            TFAIL("connection request answered with op %u", op);
    }
    puts("vv-v0202-connected");
    fflush(stdout);
    VV_TRY(receive_all(stream));
    puts("vv-v0202-received");
    fflush(stdout);
    return TEST_PASS;
}

static test_result_t test_vsock_credit_limit(struct virtio_dev *dev,
                                             struct vring *rx,
                                             struct vring *tx)
{
    struct vsock_stream stream = { .host_port = 52202, .guest_port = 52203 };
    VV_TRY(vsock_stream_open(&stream, dev, rx, tx));
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = transfer(&stream, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_CONTROL_Q(V0202, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_credit_limit,
                        "Device respects the stream credit the guest granted",
                        VIRTIO_SPEC_V1_3, "5.10.6.3.2", 1);
