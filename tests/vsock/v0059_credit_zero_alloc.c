/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0059: vsock_credit_update_zero_alloc
 *
 * Send CREDIT_UPDATE with buf_alloc set to zero. Spec 5.10.6.3
 * says the device uses buf_alloc to track peer credit. A zero
 * value means no buffer space; the device must not crash or
 * allocate negative credit.
 */
#include "villain/virtio_test.h"

static test_result_t test_vsock_credit_zero(struct virtio_dev *dev,
                                            struct vring *vr)
{
    uint8_t *page = rig_alloc_pages(1);
    struct virtio_vsock_hdr *pkt = (void *)page;
    memset(page, 0, 4096);

    pkt->src_cid = 3;
    pkt->dst_cid = 2;
    pkt->src_port = 9000;
    pkt->dst_port = 10000;
    pkt->len = 0;
    pkt->type = VIRTIO_VSOCK_TYPE_STREAM;
    pkt->op = VIRTIO_VSOCK_OP_CREDIT_UPDATE;
    pkt->flags = 0;
    pkt->buf_alloc = 0;
    pkt->fwd_cnt = 0;

    vv_desc(vr, 0, page, sizeof(*pkt), 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(V0059, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_credit_zero,
              "CREDIT_UPDATE with zero buf_alloc",
              VIRTIO_SPEC_V1_2, "5.10.6.3");
