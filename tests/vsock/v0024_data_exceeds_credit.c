/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0024: vsock_data_exceeds_peer_credit
 *
 * Send a DATA packet with len=65536 in a single descriptor (far
 * exceeding any reasonable buf_alloc). Tests that the device enforces
 * credit limits without buffer overflows.
 */
#include "villain/virtio_test.h"

static test_result_t test_vsock_data_over_credit(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    /* Allocate header + large payload area */
    uint8_t *buf = rig_alloc_pages(32); /* 128 KiB */
    struct virtio_vsock_hdr *pkt = (struct virtio_vsock_hdr *)buf;

    pkt->src_cid = 3;
    pkt->dst_cid = 2;
    pkt->src_port = 4000;
    pkt->dst_port = 4000;
    pkt->len = 65536; /* claims 64K payload */
    pkt->type = VIRTIO_VSOCK_TYPE_STREAM;
    pkt->op = VIRTIO_VSOCK_OP_RW;
    pkt->flags = 0;
    pkt->buf_alloc = 4096;
    pkt->fwd_cnt = 0;

    /* Fill payload area */
    memset(buf + sizeof(*pkt), 0xBB, 65536);

    /* Single descriptor: header + 64K payload */
    vv_desc(vr, 0, buf, sizeof(*pkt) + 65536, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(V0024, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_data_over_credit,
              "DATA packet exceeding peer buf_alloc (64K)",
              VIRTIO_SPEC_V1_2, "5.10.6.3");
