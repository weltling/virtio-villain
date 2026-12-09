/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0203: The device answers with RST where the spec requires one.
 *
 * Spec 5.10.6.5: a VIRTIO_VSOCK_OP_RST reply is sent if no listening
 * socket exists on the destination. Spec 5.10.6.4.2: the device MUST
 * send a VIRTIO_VSOCK_OP_RST reply to a packet with an unknown type.
 * Connect to a host port nobody listens on, then send a request with
 * type 0x7fff, and require an RST for each.
 */
#include "virtio/vsock_stream.h"

static test_result_t expect_rst(struct vsock_stream *stream, uint16_t type,
                                const char *what)
{
    VV_TRY(vsock_stream_send(stream, type, VIRTIO_VSOCK_OP_REQUEST,
                             VSOCK_RX_CAPACITY, NULL, 0));
    for (unsigned packets = 0; packets < 8; packets++) {
        test_result_t result = vsock_stream_receive(stream,
                                                    4 * vv_host_timeout_ms());
        if (result == TEST_REJECT)
            TFAIL("no reply to %s", what);
        VV_TRY(result);
        struct virtio_vsock_hdr *packet = (void *)stream->buffer;
        uint16_t op = packet->op;
        vsock_stream_repost(stream);
        if (op == VIRTIO_VSOCK_OP_RST)
            return TEST_PASS;
        if (op != VIRTIO_VSOCK_OP_CREDIT_UPDATE &&
            op != VIRTIO_VSOCK_OP_CREDIT_REQUEST)
            TFAIL("%s answered with op %u instead of RST", what, op);
    }
    TFAIL("no RST among the replies to %s", what);
}

static test_result_t test_vsock_rst_replies(struct virtio_dev *dev,
                                            struct vring *rx,
                                            struct vring *tx)
{
    struct vsock_stream stream = { .host_port = 52299, .guest_port = 52300 };
    VV_TRY(vsock_stream_open(&stream, dev, rx, tx));
    VV_TRY(expect_rst(&stream, VIRTIO_VSOCK_TYPE_STREAM,
                      "a request to a port without listener"));
    stream.guest_port = 52301;
    return expect_rst(&stream, 0x7fff, "a request with an unknown type");
}

REGISTER_TEST_CONTROL_Q(V0203, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_rst_replies,
                        "Device replies with RST where the spec requires",
                        VIRTIO_SPEC_V1_3, "5.10.6.4.2", 1);
