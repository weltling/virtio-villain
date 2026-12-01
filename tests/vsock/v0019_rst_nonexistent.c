/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0019: vsock_rst_nonexistent
 *
 * Send a RST packet for a connection that was never established.
 * The device must handle this gracefully - it should not panic when
 * asked to tear down a connection that doesn't exist in its state table.
 */
#include "villain/virtio_test.h"

static test_result_t test_vsock_rst_nonexistent(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct virtio_vsock_hdr *pkt = rig_alloc_pages(1);

    pkt->src_cid = 3;
    pkt->dst_cid = 2;
    pkt->src_port = 9999;
    pkt->dst_port = 9999;
    pkt->len = 0;
    pkt->type = VIRTIO_VSOCK_TYPE_STREAM;
    pkt->op = VIRTIO_VSOCK_OP_RST;
    pkt->flags = 0;
    pkt->buf_alloc = 0;
    pkt->fwd_cnt = 0;

    vv_desc(vr, 0, pkt, sizeof(*pkt), 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(V0019, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_rst_nonexistent,
              "RST for connection that was never established",
              VIRTIO_SPEC_V1_2, "5.10.6.6");
