/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0064: vsock OP_RST for a connection that was never opened.
 *
 * Spec 5.10.6.6: OP_RST tears down a connection. Send an
 * OP_RST for a fresh src_port/dst_port pair with no preceding
 * OP_REQUEST or OP_RESPONSE. The device must drop the spurious
 * reset without crashing or allocating per connection state.
 */
#include "villain/virtio_test.h"

static test_result_t test_vsock_rst_unknown(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct virtio_vsock_hdr *pkt = rig_alloc_pages(1);

    pkt->src_cid = 3;
    pkt->dst_cid = 2;
    pkt->src_port = 0xABCD;
    pkt->dst_port = 0x1234;
    pkt->len  = 0;
    pkt->type = VIRTIO_VSOCK_TYPE_STREAM;
    pkt->op   = VIRTIO_VSOCK_OP_RST;
    pkt->flags = 0;
    pkt->buf_alloc = 0x10000;
    pkt->fwd_cnt   = 0;

    vv_desc(vr, 0, pkt, sizeof(*pkt), 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(V0064, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_rst_unknown,
              "OP_RST for a never opened connection",
              VIRTIO_SPEC_V1_2, "5.10.6.6");
